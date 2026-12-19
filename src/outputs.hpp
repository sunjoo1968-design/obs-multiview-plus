#pragma once
#include "wire.hpp"
#include <QGridLayout>
#include <QScrollArea>
namespace mv {
class Outputs:public QDialog {
    LayoutConfig &local;
    QProcess hub;
    QByteArray buffer;
    QTimer heartbeat;
    QCheckBox *directory;
    QComboBox *profiles;
    QJsonObject saved;
    Wireless *channel[4]{};
    QLabel *state[4]{};
    QVector<QWidget*> controls[4];
    bool enabled[4]={true,true,false,false};
    bool exiting=false;
    int failures=0;
    static QString path(){
        char *p=obs_module_config_path("outputs.json");QString s=QString::fromUtf8(p?p:"");bfree(p);return s;
    }
    static QString id(int i){return QStringList{"pd","camera","ch3","ch4"}[i];}
    void launch(QJsonObject o){
        if(exiting)return;
        if(hub.state()==QProcess::NotRunning){
            if(o["cmd"]!="start")return;
            auto *dir=obs_get_module_data_path(obs_current_module());
            auto base=QDir(QString::fromUtf8(dir?dir:"")).absoluteFilePath("wire");
            hub.setWorkingDirectory(base);
            hub.start(base+"/python.exe",{"-B","-u",base+"/service.py","--hub"});
            if(!hub.waitForStarted(1500)){
                for(auto *c:channel)if(c&&c->key==o["id"].toString())c->receive({{"fault","data/wire 설치 확인"}});
                return;
            }
        }
        hub.write(QJsonDocument(o).toJson(QJsonDocument::Compact)+"\n");
    }
    void poll(){
        buffer+=hub.readAllStandardOutput();
        while(buffer.contains('\n')){
            int n=buffer.indexOf('\n');auto o=QJsonDocument::fromJson(buffer.left(n)).object();buffer.remove(0,n+1);
            for(auto *c:channel)if(c&&c->key==o["id"].toString())c->receive(o);
        }
    }
    QJsonObject document(bool portable){
        QJsonArray all;
        for(int i=0;i<4;++i){
            auto *c=channel[i];auto o=c->config(portable);
            if(!portable&&c->running){
                o["screen"]=c->activeWire?c->screenId:c->screen->currentData().toString();
                o["layout"]=toJson(c->layout);
            }
            o["enabled"]=enabled[i];
            if(!portable){
                o["host"]=c->activeWeb?c->options["host"].toString():c->hosts->currentText();
                o["port"]=c->activeWeb?c->options["port"].toInt():c->port->value();
                o["last"]=QJsonArray{c->activeWire,c->activeNdi,c->activeWeb};
                if(!c->backup.tiles.isEmpty())o["backup"]=toJson(c->backup);
            }
            all.append(o);
        }
        return {{"schema",1},{"channels",all},{"directory",directory->isChecked()}};
    }
    void save(){
        if(exiting)return;
        auto doc=document(false);doc["presets"]=saved;
        QDir().mkpath(QFileInfo(path()).absolutePath());
        if(!storeFile(path(),doc))setWindowTitle("설정 저장 실패 · "+QString(Identity));
    }
    void visibleRows(){
        for(int i=0;i<4;i++)for(auto *w:controls[i])w->setVisible(enabled[i]);
    }
    bool restoreDoc(QJsonObject doc,bool portable){
        auto rows=doc["channels"].toArray();if(doc["schema"].toInt()!=1||rows.size()!=4)return false;
        for(auto row:rows){
            LayoutConfig tmp;auto item=row.toObject();
            if(!item["enabled"].isBool()||!item["name"].isString()||
                item["keep"].toArray().size()!=3||item["restore"].toArray().size()!=3||
                !fromJson(item["layout"].toObject(),tmp))return false;
        }
        if(portable&&!confirm("현재 출력을 중지하고 구성을 불러올까요? 모니터와 주소를 다시 확인하세요."))return false;
        directory->setChecked(doc["directory"].toBool());
        for(int i=0;i<4;i++){
            auto *c=channel[i];auto row=rows[i].toObject();
            c->stop();c->hide();enabled[i]=row["enabled"].toBool();
            c->backup={};c->load(row,portable);
            if(portable){c->hosts->setCurrentIndex(-1);c->port->setValue(8585);continue;}
            fromJson(row["backup"].toObject(),c->backup);
            c->hosts->setCurrentIndex(c->hosts->findText(row["host"].toString()));
            c->port->setValue(row["port"].toInt(8585));
        }
        visibleRows();
        if(!portable){
            saved=doc["presets"].toObject();profiles->addItems(saved.keys());
            for(int i=0;i<4;i++)if(enabled[i]){
                auto *c=channel[i];auto last=rows[i].toObject()["last"].toArray();
                bool was[]={c->wired->isChecked(),c->ndi->isChecked(),c->web->isChecked()};
                c->wired->setChecked(c->restore[0]->isChecked()&&last.at(0).toBool());
                c->ndi->setChecked(c->restore[1]->isChecked()&&last.at(1).toBool());
                c->web->setChecked(c->restore[2]->isChecked()&&last.at(2).toBool()&&c->hosts->currentIndex()>=0);
                if(c->wired->isChecked()||c->ndi->isChecked()||c->web->isChecked())apply(i,false);
                else{c->wired->setChecked(was[0]);c->ndi->setChecked(was[1]);c->web->setChecked(was[2]);}
            }
        }else save();
        return true;
    }
    bool confirm(QString message){
        return QMessageBox::question(this,"SJ-Multiview",message,QMessageBox::Yes|QMessageBox::No,QMessageBox::No)==QMessageBox::Yes;
    }
    bool check(int i){
        auto *c=channel[i];
        QString error=validateLayout(c->draft);
        if(c->wired->isChecked()&&c->screen->currentData().toString().isEmpty())error="출력 모니터를 선택하세요.";
        if(c->ndi->isChecked()&&c->sender->text().trimmed().isEmpty())error="NDI 송출 이름을 입력하세요.";
        if(c->web->isChecked()&&c->hosts->currentIndex()<0)error="내부 IP를 선택하세요.";
        for(auto *o:channel)if(o!=c&&o->running){
            if(c->wired->isChecked()&&o->activeWire&&o->screenId==c->screen->currentData().toString())error="이미 사용 중인 모니터입니다.";
            if(c->ndi->isChecked()&&o->activeNdi&&o->liveSender.compare(c->sender->text().trimmed(),Qt::CaseInsensitive)==0)error="다른 NDI 이름을 지정하세요.";
            if(c->web->isChecked()&&o->activeWeb&&(o->options["host"]!=c->hosts->currentText()||o->options["port"].toInt()!=c->port->value()))error="다른 채널과 같은 웹 IP 및 포트를 선택하세요.";
        }
        if(error.isEmpty())return true;
        c->status->setText(error);state[i]->setText(error);return false;
    }
    void apply(int i,bool persist=true){
        auto *c=channel[i];if(!check(i))return;
        for(auto &t:c->draft.tiles)if(!t.uuid.isEmpty()){
            auto *s=obs_get_source_by_uuid(t.uuid.toUtf8().constData());
            if(s)t.binding=PanelState::name(s);obs_source_release(s);
        }
        c->directory=directory->isChecked();
        const bool n=c->ndi->isChecked(),w=c->web->isChecked(),monitor=c->wired->isChecked();
        const bool sameMedia=c->running&&c->options["audio"].toBool()==c->audio->isChecked()&&
            c->options["fps"].toInt()==c->rate->currentText().toInt()&&
            c->options["auto"].toBool()==c->adaptive->isChecked()&&
            c->options["mbps"].toInt()==c->mbps->value()&&
            qMax(c->width,c->height)==c->size->currentData().toInt()&&toJson(c->draft)==toJson(c->layout);
        if(!monitor&&!n&&!w)c->stop();
        else if(sameMedia){
            const auto target=c->screen->currentData().toString();
            if(!monitor||target!=c->screenId||c->full->isChecked()!=c->liveFull)c->detach();
            c->screenId=target;c->activeWire=monitor;c->liveFull=c->full->isChecked();
            c->attach();
            if(c->projector)c->projector->setCursor(c->cursor->isChecked()?Qt::BlankCursor:Qt::ArrowCursor);
            // Change only the sinks that need reopening. Preserve the other transport.
            if(c->activeWeb&&w&&(c->options["host"]!=c->hosts->currentText()||c->options["port"].toInt()!=c->port->value()))
                c->network(c->activeNdi,false,true);
            if(c->activeNdi&&n&&c->liveSender!=c->sender->text().trimmed())
                c->network(false,c->activeWeb,true);
            c->options["host"]=c->hosts->currentText();c->options["port"]=c->port->value();
            c->network(n,w);
        }else c->start();
        updateRow(i);
        if(persist)save();
    }
    void edit(int i){
        auto *c=channel[i];QVector<LayoutConfig> choices;
        for(auto *o:channel)choices.append(o->draft);
        Designer dlg(this,c->draft,local,choices);
        if(dlg.exec()!=QDialog::Accepted)return;
        c->backup=c->draft;c->draft=dlg.board->c;
        c->mode->setText(QString("%1칸").arg(c->draft.tiles.size()));
        if(c->running)apply(i);else save();
    }
    void add(int copy=-1){
        for(int i=0;i<4;i++)if(!enabled[i]){
            enabled[i]=true;auto *c=channel[i];
            if(copy>=0)c->load(channel[copy]->config(true),true);
            else {c->draft=local;c->ndi->setChecked(false);c->web->setChecked(false);c->wired->setChecked(false);}
            c->title->setText(QString("Monitor %1").arg(i+1));c->sender->setText("SJ-"+c->title->text());
            visibleRows();save();return;
        }
        QMessageBox::information(this,"채널","최대 4채널입니다.");
    }
    void identify(){
        int num=0;
        for(auto *s:QGuiApplication::screens()){
            auto *label=new QLabel(QString::number(++num)+"  "+s->name(),nullptr,Qt::Tool|Qt::FramelessWindowHint|Qt::WindowStaysOnTopHint);
            label->setStyleSheet("font-size:34px;background:#224888;color:white;padding:24px");
            label->setAttribute(Qt::WA_ShowWithoutActivating);label->adjustSize();
            label->move(s->geometry().center()-label->rect().center());label->show();
            QTimer::singleShot(1800,label,&QObject::deleteLater);
        }
    }
    void updateRow(int i){
        auto *c=channel[i];if(!enabled[i])return;
        if(c->activeWire)c->attach();
        QStringList links;
        if(c->activeWire)links<<(c->drawing?"유선 출력 중":"모니터 연결 대기");
        if(c->activeNdi)links<<"NDI";
        if(c->activeWeb)links<<"WebRTC";
        QString text=c->status->text();
        if(!links.isEmpty()&&text!="유선 전용")text=links.join(" + ")+"    "+text;
        if(c->activeWire&&!c->drawing&&text=="유선 전용")text="모니터 연결 대기";
        if(state[i]->text()!=text)state[i]->setText(text);
    }
public:
    static bool hasRestore(){
        for(auto row:readFile(path())["channels"].toArray()){
            auto x=row.toObject();for(int i=0;i<3;i++)if(x["restore"].toArray().at(i).toBool()&&x["last"].toArray().at(i).toBool())return true;
        }
        return false;
    }
    Outputs(QWidget *parent,LayoutConfig &config):QDialog(parent),local(config){
        setWindowTitle(QString("SJ-Multiview · 출력 관리 · ")+Identity);
        auto *v=new QVBoxLayout(this);
        setObjectName("outputManager");ui::decorate(this,v,"출력 관리");
        ui::fit(this,900,530);
        auto *grid=new QGridLayout;
        grid->setHorizontalSpacing(7);grid->setVerticalSpacing(6);grid->setColumnStretch(1,1);
        auto bar=[&](){auto *l=new QHBoxLayout;v->addLayout(l);return l;};
        auto btn=[this](QString text,auto callback){
            auto *b=new QPushButton(text);b->setAutoDefault(false);
            if(text=="시작 / 적용")ui::role(b,"primary");
            if(text.contains("중지"))ui::role(b,"stop");connect(b,&QPushButton::clicked,this,callback);return b;};
        auto *top=bar();
        top->addWidget(btn("+ 채널",[this]{add();}));
        top->addWidget(btn("모니터 식별",[this]{identify();}));
        top->addWidget(btn("새로고침",[this]{for(auto *c:channel)c->refreshScreens();}));
        directory=new QCheckBox("대표 주소에서 채널 선택 허용");top->addWidget(directory);
        top->addStretch();top->addWidget(btn("전체 출력 중지",[this]{if(confirm("모든 채널 출력을 중지할까요?")){for(auto *c:channel)c->stop();save();}}));
        v->addWidget(ui::section("채널별 출력"));
        v->addLayout(grid);
        QStringList heads={"주소 경로","채널 이름","유선","NDI","WebRTC","배치","적용","연결","중지","기타"};
        for(int j=0;j<heads.size();j++){
            auto *h=new QLabel(heads[j]);h->setProperty("sjMuted",true);
            grid->addWidget(h,0,j,j<2?Qt::AlignLeft:Qt::AlignCenter);
        }
        for(int i=0;i<4;i++){
            auto *c=channel[i]=new Wireless(this,local);
            c->key=id(i);c->setObjectName("channel_"+id(i));c->draft=i==0?makeOutput(0,local):local;
            c->title->setText(i==0?"PD Monitor":i==1?"Camera Monitor":QString("Monitor %1").arg(i+1));
            c->sender->setText("SJ-"+c->title->text());c->mode->setText(c->title->text());
            c->send=[this](QJsonObject x){launch(x);};
            c->applyRequest=[this,i]{apply(i);};
            c->stopRequest=[this,c,i]{c->stop();updateRow(i);save();};
            // Matrix controls mirror the detailed dialog without reparenting its inputs.
            int col=0;
            auto place=[&](QWidget *w){controls[i].append(w);grid->addWidget(w,1+i*2,col,(col>=2&&col<=4)?Qt::AlignCenter:Qt::Alignment{});++col;};
            place(new QLabel("/"+id(i)));
            auto *name=new QLineEdit(c->title->text());name->setObjectName("matrixName_"+id(i));name->setMaxLength(48);
            connect(name,&QLineEdit::textChanged,c->title,&QLineEdit::setText);
            connect(c->title,&QLineEdit::textChanged,name,&QLineEdit::setText);place(name);
            for(auto *box:{c->wired,c->ndi,c->web}){
                auto *b=new QCheckBox;
                b->setAccessibleName(id(i)+" "+box->text());
                b->setToolTip(box->text()+" 출력 선택 · 시작 / 적용으로 반영");
                connect(b,&QCheckBox::toggled,box,&QCheckBox::setChecked);
                connect(box,&QCheckBox::toggled,b,&QCheckBox::setChecked);place(b);
            }
            place(btn("편집",[this,i]{edit(i);}));
            place(btn("시작 / 적용",[this,i]{apply(i);}));
            place(btn("설정 · QR",[c]{c->tabs->setCurrentIndex(c->activeWeb?2:0);c->show();c->raise();}));
            place(btn("중지",c->stopRequest));
            auto *actions=new QPushButton("⋯");actions->setToolTip("채널 복제 · 이전 배치 복원 · 삭제");auto *menu=new QMenu(actions);actions->setMenu(menu);
            menu->addAction("채널 복제",this,[this,i]{add(i);});
            menu->addAction("이전 배치 복원",this,[this,c,i]{if(!c->backup.tiles.empty()){std::swap(c->backup,c->draft);if(c->running)apply(i);else save();}});
            menu->addAction("채널 삭제",this,[this,c,i]{if(confirm("채널을 중지하고 삭제할까요?")){c->stop();c->hide();enabled[i]=false;visibleRows();save();}});
            place(actions);
            state[i]=new QLabel("송출 정지");state[i]->setProperty("sjState",true);state[i]->setTextFormat(Qt::PlainText);state[i]->setWordWrap(true);
            grid->addWidget(state[i],2+i*2,0,1,10);controls[i].append(state[i]);
        }
        v->addStretch();v->addWidget(ui::section("송출 구성 프리셋"));auto *preset=bar();profiles=new QComboBox;profiles->setObjectName("outputPresets");profiles->setEditable(true);profiles->lineEdit()->setPlaceholderText("구성 이름 입력");profiles->setMinimumWidth(140);preset->addWidget(profiles);
        preset->addWidget(btn("구성 저장",[this]{auto n=profiles->currentText().trimmed();if(n.isEmpty())return;if(!saved.contains(n))profiles->addItem(n);profiles->setCurrentText(n);saved[n]=document(true);save();}));
        preset->addWidget(btn("불러오기",[this]{restoreDoc(saved[profiles->currentText()].toObject(),true);}));
        preset->addWidget(btn("내보내기",[this]{auto p=QFileDialog::getSaveFileName(this,"구성 내보내기",{},"JSON (*.json)");if(!p.isEmpty()&&!storeFile(p,document(true)))QMessageBox::warning(this,"저장","쓰기 실패");}));
        preset->addWidget(btn("가져오기",[this]{auto p=QFileDialog::getOpenFileName(this,"구성 가져오기",{},"JSON (*.json)");if(!p.isEmpty()&&!restoreDoc(readFile(p),true))QMessageBox::information(this,"구성","가져오지 않았습니다.");}));
        v->addWidget(new QLabel("출력 선택 후 시작 / 적용 · 추가 채널은 인코더와 네트워크 부하를 확인하세요."));
        connect(&hub,&QProcess::readyReadStandardOutput,this,[this]{poll();});
        connect(&hub,&QProcess::finished,this,[this]{
            if(exiting)return;
            buffer.clear();
            for(auto *c:channel)if(c->registered){
                c->registered=false;c->qr->clear();c->url->clear();c->token.clear();c->clients->clear();
                c->status->setText("송출 프로세스 종료");
                if(failures<2)QTimer::singleShot(1800,this,[c]{if(c->running&&!c->registered)c->network(c->activeNdi,c->activeWeb);});
            }
            if(failures>=2)for(auto *c:channel)if(!c->registered){c->activeWeb=false;c->activeNdi=false;}
            ++failures;
        });
        connect(qApp,&QGuiApplication::screenRemoved,this,[this](QScreen *s){for(auto *c:channel){if(c->attached==s)c->detach();c->refreshScreens();}});
        connect(qApp,&QGuiApplication::screenAdded,this,[this](QScreen*){for(auto *c:channel)c->refreshScreens();});
        connect(&heartbeat,&QTimer::timeout,this,[this]{for(int i=0;i<4;i++)updateRow(i);});
        heartbeat.start(750);visibleRows();restoreDoc(readFile(path()),false);
    }
    void openCamera(){if(!enabled[1]){show();return;}channel[1]->tabs->setCurrentIndex(1);channel[1]->show();channel[1]->raise();}
    void onHidden(){
        for(auto *c:channel)if(c->running){
            if(!c->keep[0]->isChecked()){c->activeWire=false;c->detach();}
            bool n=c->activeNdi&&c->keep[1]->isChecked(),w=c->activeWeb&&c->keep[2]->isChecked();
            if(n!=c->activeNdi||w!=c->activeWeb||(!c->activeWire&&!n&&!w))c->network(n,w);
        }
        save();
    }
    ~Outputs()override{
        exiting=true;heartbeat.stop();hub.disconnect(this);
        if(hub.state()!=QProcess::NotRunning){hub.write("stop\n");hub.closeWriteChannel();if(!hub.waitForFinished(1800)){hub.kill();hub.waitForFinished(500);}}
        for(auto *c:channel)delete c;
    }
};
}
