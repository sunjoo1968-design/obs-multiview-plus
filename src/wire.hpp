#pragma once
#include "video-tile.hpp"
#include <QProcess>
#include <QPainter>
#include <QNetworkInterface>
#include <QFormLayout>
#include <QDialog>
#include <QRandomGenerator>
#include <QUuid>
#include <QListWidget>
#include <QCheckBox>
#include <QSpinBox>
#include <QClipboard>
#include <QLineEdit>
#include <QJsonArray>
#include <QPushButton>
#include <QLabel>
#include <QTimer>
#include <QComboBox>
#include <QJsonDocument>
#include <QDir>
#include <atomic>
#include <chrono>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace mv {
class Wireless final : public QDialog {
    LayoutConfig &local, layout;
    QVector<VideoTile*> tiles;
    QProcess process;
    QTimer monitor;
    QCheckBox *ndi, *web, *labels, *pgm, *pvw, *audio, *adaptive;
    QComboBox *hosts, *size, *rate;
    QLineEdit *sender;
    QSpinBox *mbps, *port;
    QListWidget *clients;
    QLabel *status, *qr, *url, *mode;
    QString token;
    HANDLE mapping = nullptr;
    uint8_t *mem = nullptr;
    gs_texrender_t *target = nullptr;
    gs_stagesurf_t *buffers[2]{};
    gs_texture_t *overlay = nullptr;
    QImage pending;
    std::mutex imageMutex;
    int width=0,height=0,fps=0,index=0;
    bool primed=false, running=false, sound=false, separate=false;
    std::chrono::steady_clock::time_point next{};
    QByteArray lines;
    static constexpr int header=64, ring=65536;

    QRect cell(const TileConfig &t) const {
        int x=t.x*width/layout.columns, y=t.y*height/layout.rows;
        return {x,y,(t.x+t.w)*width/layout.columns-x,(t.y+t.h)*height/layout.rows-y};
    }
    static void mix(void *ctx,size_t,audio_data *data) {
        auto &s=*static_cast<Wireless*>(ctx);
        if(!data->data[0] || !data->data[1]) return;
        auto pos=reinterpret_cast<volatile LONG*>(s.mem+8);
        auto out=reinterpret_cast<float*>(s.mem+header+s.width*s.height*4);
        uint32_t start=uint32_t(*pos);
        for(uint32_t i=0;i<data->frames;i++)
            for(int c=0;c<2;c++) out[2*((start+i)%ring)+c]=reinterpret_cast<float*>(data->data[c])[i];
        InterlockedExchange(pos,LONG((start+data->frames)%ring));
    }
    static void render(void *ctx) { static_cast<Wireless*>(ctx)->compose(); }
    void compose() {
        auto now=std::chrono::steady_clock::now();
        if(!*reinterpret_cast<volatile uint8_t*>(mem+4) || now<next) return;
        auto step=std::chrono::nanoseconds(1000000000/fps);
        next=std::max(now,next+step/2)+step/2;
        if(!target) target=gs_texrender_create(GS_BGRA,GS_ZS_NONE);
        if(!target) return;
        gs_texrender_reset(target);
        if(!gs_texrender_begin(target,width,height)) return;
        vec4 bg{}; bg.w=1;
        gs_clear(GS_CLEAR_COLOR,&bg,0,0);
        gs_blend_state_push();
        gs_blend_function(GS_BLEND_ONE,GS_BLEND_INVSRCALPHA);
        for(int i=0;i<tiles.size();++i) {
            auto *v=tiles[i];
            std::lock_guard<std::mutex> lock(v->mutex_);
            bool program=v->renderProgram_;
            if(!program && !v->source_) continue;
            obs_video_info info{};
            if(program&&!obs_get_video_info(&info)) continue;
            int w=program?info.base_width:obs_source_get_width(v->source_);
            int h=program?info.base_height:obs_source_get_height(v->source_);
            if(!w||!h) continue;
            auto r=cell(layout.tiles[i]);
            QSize fit=QSize(w,h).scaled(r.size(),Qt::KeepAspectRatio);
            if(fit.isEmpty()) continue;
            gs_viewport_push(); gs_projection_push(); gs_matrix_push(); gs_matrix_identity();
            gs_set_viewport(r.x()+(r.width()-fit.width())/2,r.y()+(r.height()-fit.height())/2,fit.width(),fit.height());
            gs_ortho(0,float(w),0,float(h),-100,100);
            if(program) obs_render_main_texture();
            else obs_source_video_render(v->source_);
            gs_matrix_pop(); gs_projection_pop(); gs_viewport_pop();
        }
        QImage image;
        {std::unique_lock<std::mutex> lock(imageMutex,std::try_to_lock);
         if(lock) image.swap(pending);}
        if(!image.isNull()){
            if(!overlay) overlay=gs_texture_create(width,height,GS_BGRA,1,nullptr,GS_DYNAMIC);
            if(overlay) gs_texture_set_image(overlay,image.constBits(),width*4,false);
        }
        if(overlay) {
            gs_ortho(0,float(width),0,float(height),-100,100);
            auto *e=obs_get_base_effect(OBS_EFFECT_DEFAULT);
            gs_effect_set_texture(gs_effect_get_param_by_name(e,"image"),overlay);
            while(gs_effect_loop(e,"Draw")) gs_draw_sprite(overlay,0,width,height);
        }
        gs_blend_state_pop();
        gs_texrender_end(target);
        auto &buf=buffers[index];
        if(!buf) buf=gs_stagesurface_create(width,height,GS_BGRA);
        if(!buf) return;
        gs_stage_texture(buf,gs_texrender_get_texture(target));
        index^=1;
        uint8_t *raw=nullptr; uint32_t pitch=0;
        if(primed && gs_stagesurface_map(buffers[index],&raw,&pitch)) {
            InterlockedIncrement(reinterpret_cast<volatile LONG*>(mem));
            for(int y=0;y<height;y++) memcpy(mem+header+y*width*4,raw+y*pitch,width*4);
            InterlockedIncrement(reinterpret_cast<volatile LONG*>(mem));
            gs_stagesurface_unmap(buffers[index]);
        }
        primed=true;
    }
    QString last;
    void tick(){
        if(!running) return;
        if(!separate) mode->setText(toJson(layout)==toJson(local)?"현재 화면 복사":"현재 화면 변경됨 · 반영하려면 다시 적용");
        QString key=QString::number(labels->isChecked()+2*pgm->isChecked()+4*pvw->isChecked());
        for(auto *v:tiles){
            v->refresh();
            key+=QString::number(v->busFlags())+":"+v->name_->text()+"|"+v->message_->text()+";";
        }
        if(key==last) return;
        last=key;
        QImage image(width,height,QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        for(int i=0;i<tiles.size();i++){
            auto *v=tiles[i]; QRect r=cell(layout.tiles[i]);
            p.save();p.setClipRect(r);
            QColor color=(pgm->isChecked()&&(v->busFlags()&1))?QColor("#ef4444"):
                (pvw->isChecked()&&(v->busFlags()&2))?QColor("#16a34a"):QColor("#252b34");
            p.setPen(QPen(color,4));p.drawRect(r.adjusted(2,2,-2,-2));
            auto font=p.font();font.setPixelSize(qBound(11,r.height()/15,30));font.setBold(true);
            p.setFont(font);p.setPen(Qt::white);
            if(!v->message_->isHidden()) p.drawText(r,Qt::AlignCenter|Qt::TextWordWrap,v->message_->text());
            else if(labels->isChecked()){
                auto title=p.fontMetrics().elidedText(v->name_->text(),Qt::ElideRight,qMax(1,r.width()-16));
                QRect caption(0,0,p.fontMetrics().horizontalAdvance(title)+12,p.fontMetrics().height()+6);
                caption.moveCenter(r.center());caption.moveBottom(r.bottom()-4);
                p.fillRect(caption,color);p.drawText(caption,Qt::AlignCenter,title);
            }
            p.restore();
        }
        p.end();
        std::lock_guard<std::mutex> lock(imageMutex);pending.swap(image);
    }


    void stop(){
        if(running){
            running=false;
            monitor.stop();
            obs_remove_main_rendered_callback(render,this);
            if(sound) audio_output_disconnect(obs_get_audio(),0,mix,this);
            obs_enter_graphics();
            for(auto &b:buffers){if(b) gs_stagesurface_destroy(b); b=nullptr;}
            if(target) gs_texrender_destroy(target);
            if(overlay) gs_texture_destroy(overlay);
            target=nullptr;overlay=nullptr;
            obs_leave_graphics();
            qDeleteAll(tiles);tiles.clear();
        }
        if(process.state()!=QProcess::NotRunning){
            process.write("stop\n");process.closeWriteChannel();
            if(!process.waitForFinished(700)){process.kill();process.waitForFinished(500);}
        }
        if(mem) UnmapViewOfFile(mem);
        if(mapping) CloseHandle(mapping);
        mem=nullptr;mapping=nullptr;last.clear();pending={};primed=false;token.clear();
        clients->clear();qr->clear();url->clear();lines.clear();
        status->setText("송출 정지");
    }
    void start(){
        stop();
        if(!ndi->isChecked()&&!web->isChecked()){status->setText("NDI 또는 WebRTC 선택");return;}
        if(ndi->isChecked()&&sender->text().trimmed().isEmpty()){status->setText("NDI 송출 이름 입력");return;}
        if(web->isChecked()&&hosts->currentText().isEmpty()){status->setText("내부망 주소 없음");return;}
        if(!separate) layout=local;
        if(!validateLayout(layout).isEmpty()){status->setText("레이아웃 확인 필요");return;}
        width=size->currentData().toInt();height=width*9/16;
        if(layout.portrait) std::swap(width,height);
        fps=rate->currentText().toInt();
        QString tag="Local\\SJMV"+QUuid::createUuid().toString(QUuid::Id128);
        DWORD bytes=header+width*height*4+ring*8;
        mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,bytes,reinterpret_cast<LPCWSTR>(tag.utf16()));
        if(mapping) mem=static_cast<uint8_t*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,bytes));
        if(!mem){stop();status->setText("영상 버퍼 생성 실패");return;}
        for(auto &t:layout.tiles){
            auto *v=new VideoTile(t,false,this);
            v->hide();v->offscreen_=true;tiles.append(v);
        }
        audio_convert_info format{48000,AUDIO_FORMAT_FLOAT_PLANAR,SPEAKERS_STEREO};
        sound=audio->isChecked()&&audio_output_connect(obs_get_audio(),0,&format,mix,this);
        running=true;
        if(audio->isChecked()&&!sound){stop();status->setText("오디오 연결 실패");return;}
        tick();
        if(!running) return;
        obs_add_main_rendered_callback(render,this);
        monitor.start(150);
        QJsonArray cells;
        for(auto &t:layout.tiles){auto r=cell(t);cells.append(QJsonArray{r.x(),r.y(),r.width(),r.height()});}
        QJsonObject options{{"tag",tag},{"width",width},{"height",height},{"fps",fps},
            {"mbps",mbps->value()},{"host",hosts->currentText()},{"port",port->value()},
            {"ndi",ndi->isChecked()?sender->text().trimmed():QString()},
            {"web",web->isChecked()},{"audio",sound},{"auto",adaptive->isChecked()},{"cells",cells}};
        const char *dir=obs_get_module_data_path(obs_current_module());
        QString base=QDir(QString::fromUtf8(dir?dir:"")).absoluteFilePath("wire");
        if(!dir || !QFileInfo::exists(base+"/service.py")){stop();status->setText("data/wire 설치 확인 필요");return;}
        status->setText("연결 준비 중");
        process.setWorkingDirectory(base);
        process.start(base+"/python.exe",{"-B","-u",base+"/service.py"});
        if(!process.waitForStarted(1500)){stop();status->setText("송출 모듈 실행 실패");return;}
        process.write(QJsonDocument(options).toJson(QJsonDocument::Compact)+"\n");
    }
public:
    Wireless(QWidget *parent,LayoutConfig &config):QDialog(parent),local(config) {
        setWindowTitle("SJ-Multiview · 무선 송출");
        auto *form=new QFormLayout(this);
        auto *use=new QPushButton("현재 화면"), *load=new QPushButton("송출 프리셋 열기");
        mode=new QLabel("현재 화면");
        form->addRow(use,load);form->addRow("레이아웃",mode);
        connect(use,&QPushButton::clicked,this,[this]{separate=false;mode->setText("현재 화면");});
        connect(load,&QPushButton::clicked,this,[this]{
            auto path=QFileDialog::getOpenFileName(this,"송출 프리셋",{},"JSON (*.json)");
            if(path.isEmpty()) return;
            QFile f(path);LayoutConfig c;QString e;
            if(!f.open(QIODevice::ReadOnly)||!fromJson(QJsonDocument::fromJson(f.readAll()).object(),c,&e)){
                status->setText("프리셋 확인 필요 "+e);return;
            }
            stop();separate=true;layout=c;mode->setText(QFileInfo(path).fileName());
        });
        ndi=new QCheckBox("NDI");sender=new QLineEdit("SJ-Multiview");form->addRow(ndi,sender);
        web=new QCheckBox("WebRTC");hosts=new QComboBox;
        for(auto a:QNetworkInterface::allAddresses())
            if(a.protocol()==QAbstractSocket::IPv4Protocol && (a.isInSubnet(QHostAddress("192.168.0.0"),16)||
                a.isInSubnet(QHostAddress("10.0.0.0"),8)||a.isInSubnet(QHostAddress("172.16.0.0"),12))) hosts->addItem(a.toString());
        form->addRow(web,hosts);
        port=new QSpinBox;port->setRange(1024,65535);port->setValue(8585);form->addRow("웹 포트",port);
        size=new QComboBox;for(int w:{960,1280,1920}) size->addItem(QString("%1 × %2 · 자동 회전").arg(w).arg(w*9/16),w);
        size->setCurrentIndex(2);form->addRow("출력",size);
        rate=new QComboBox;rate->addItems({"15","30","60"});rate->setCurrentIndex(1);
        form->addRow("FPS",rate);
        mbps=new QSpinBox;mbps->setRange(1,20);mbps->setValue(6);mbps->setSuffix(" Mbps");
        adaptive=new QCheckBox("자동 화질");adaptive->setChecked(true);form->addRow(adaptive,mbps);
        auto *opts=new QHBoxLayout;
        for(auto *b:{labels=new QCheckBox("이름"),pgm=new QCheckBox("PGM"),pvw=new QCheckBox("PVW"),audio=new QCheckBox("음성")})
            {opts->addWidget(b);b->setChecked(b!=audio);}
        form->addRow(opts);
        auto *apply=new QPushButton("송출 시작 / 다시 적용"),*end=new QPushButton("정지");
        form->addRow(apply,end);
        status=new QLabel("송출 정지");status->setWordWrap(true);status->setMinimumWidth(360);
        status->setTextFormat(Qt::PlainText);form->addRow(status);
        qr=new QLabel;url=new QLabel;url->setTextInteractionFlags(Qt::TextSelectableByMouse);
        auto *copy=new QPushButton("접속 링크 복사");
        form->addRow(copy,url);form->addRow(qr);
        clients=new QListWidget;clients->setMaximumHeight(70);form->addRow(clients);
        auto *kick=new QPushButton("선택 IP 차단");form->addRow(kick,new QLabel(mv::Identity));
        connect(copy,&QPushButton::clicked,this,[this]{QApplication::clipboard()->setText(token);});
        connect(kick,&QPushButton::clicked,this,[this]{
            if(auto *item=clients->currentItem()) process.write("block "+item->text().section(' ',0,0).toUtf8()+"\n");
        });
        connect(apply,&QPushButton::clicked,this,[this]{start();});
        connect(end,&QPushButton::clicked,this,[this]{stop();});
        connect(&monitor,&QTimer::timeout,this,[this]{tick();});
        connect(&process,&QProcess::readyReadStandardOutput,this,[this]{
            lines+=process.readAllStandardOutput();
            while(lines.contains('\n')){
                auto n=lines.indexOf('\n');auto o=QJsonDocument::fromJson(lines.left(n)).object();lines.remove(0,n+1);
                if(o.contains("link")){
                    token=o["link"].toString();url->setText(token.section('#',0,0)+QStringLiteral("\n접속번호 ")+o["pin"].toString());
                    QPixmap pix;pix.loadFromData(QByteArray::fromBase64(o["qr"].toString().toLatin1()));
                    qr->setPixmap(pix.scaled(155,155));
                }
                if(o.contains("status")) status->setText(o["status"].toString());
                if(o.contains("clients")){
                    QString selected=clients->currentItem()?clients->currentItem()->text().section(' ',0,0):QString();clients->clear();
                    for(auto c:o["clients"].toArray())clients->addItem(c.toString());
                    if(!selected.isEmpty()) for(int i=0;i<clients->count();i++) if(clients->item(i)->text().section(' ',0,0)==selected) clients->setCurrentRow(i);
                }
            }
        });
        connect(&process,&QProcess::finished,this,[this]{
            if(!running) return;
            auto msg=QString::fromLocal8Bit(process.readAllStandardError()).trimmed().right(220);
            stop();status->setText("송출 중단 · "+msg);
        });
    }
    ~Wireless() override {stop();}
};
}



