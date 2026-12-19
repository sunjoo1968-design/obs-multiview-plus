#pragma once
#include "video-tile.hpp"
#include <QScrollArea>
#include "panels.hpp"
#include "designer.hpp"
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
        bool networkFrame=*reinterpret_cast<volatile uint8_t*>(mem+4)!=0;
        if((!drawing&&!networkFrame)||now<next)return;
        auto step=std::chrono::nanoseconds(1000000000/fps);
        next=(next+step<now?now:next)+step-std::chrono::microseconds(300);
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
        if(!networkFrame)return;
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
        QString signature=QString::number(labels->isChecked()+2*pgm->isChecked()+4*pvw->isChecked());
        bool pd=false;
        for(auto &t:layout.tiles)if(t.kind==TileKind::Tree||t.kind==TileKind::Sources)pd=true;
        if(pd){panels.update();signature+=panels.signature()+QString("/%1/%2/%3/%4").arg(fontSize->value()).arg(treeStart->value()).arg(sourceStart->value()).arg(follow->isChecked());}
        for(auto *v:tiles){
            v->refresh();
            signature+=QString::number(v->busFlags())+":"+v->name_->text()+"|"+v->message_->text()+";";
        }
        if(signature==last) return;
        last=signature;
        QImage image(width,height,QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter p(&image);
        for(int i=0;i<tiles.size();i++){
            auto *v=tiles[i]; QRect r=cell(layout.tiles[i]);
            p.save();p.setClipRect(r);
            auto kind=layout.tiles[i].kind;
            if(kind==TileKind::Tree||kind==TileKind::Sources){
                bool tree=kind==TileKind::Tree;
                panels.draw(p,r,tree,fontSize->value(),follow->isChecked(),(tree?treeStart:sourceStart)->value()-1);
                p.restore();continue;
            }
            QColor color=(pgm->isChecked()&&(v->busFlags()&1))?QColor("#ef4444"):
                (pvw->isChecked()&&(v->busFlags()&2))?QColor("#16a34a"):QColor("#252b34");
            p.setPen(QPen(color,4));p.drawRect(r.adjusted(2,2,-2,-2));
            auto font=p.font();font.setPixelSize(qBound(11,r.height()/15,30));font.setBold(true);
            p.setFont(font);p.setPen(Qt::white);
            if(pd&&(kind==TileKind::Program||kind==TileKind::Preview)){
                auto name=kind==TileKind::Program?"PGM · "+panels.gName:"PVW · "+(panels.pName.isEmpty()?QString("프리뷰 없음"):panels.pName);
                font.setPixelSize(fontSize->value());p.setFont(font);QRect bar(r.left(),r.top(),r.width(),p.fontMetrics().height()+8);
                p.fillRect(bar,kind==TileKind::Program?QColor("#a32434"):QColor("#10664c"));
                p.drawText(bar,Qt::AlignCenter,p.fontMetrics().elidedText(name,Qt::ElideRight,r.width()-8));
            }else if(!v->message_->isHidden()) p.drawText(r,Qt::AlignCenter|Qt::TextWordWrap,v->message_->text());
            else if(labels->isChecked()){
                auto captionText=p.fontMetrics().elidedText(v->name_->text(),Qt::ElideRight,qMax(1,r.width()-16));
                QRect caption(0,0,p.fontMetrics().horizontalAdvance(captionText)+12,p.fontMetrics().height()+6);
                caption.moveCenter(r.center());caption.moveBottom(r.bottom()-4);
                p.fillRect(caption,color);p.drawText(caption,Qt::AlignCenter,captionText);
            }
            p.restore();
        }
        p.end();
        std::lock_guard<std::mutex> lock(imageMutex);pending.swap(image);
    }


    void stop(){
        if(running){
            running=false;detach();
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
        if(registered)send({{"cmd","stop"},{"id",key}});
        registered=activeWire=activeNdi=activeWeb=false;
        if(mem) UnmapViewOfFile(mem);
        if(mapping) CloseHandle(mapping);
        mem=nullptr;mapping=nullptr;last.clear();pending={};primed=false;token.clear();
        clients->clear();qr->clear();url->clear();lines.clear();
        status->setText("송출 정지");
    }
    void start(){
        stop();
        if(!wired->isChecked()&&!ndi->isChecked()&&!web->isChecked()){status->setText("NDI 또는 WebRTC 선택");return;}
        if(ndi->isChecked()&&sender->text().trimmed().isEmpty()){status->setText("NDI 송출 이름 입력");return;}
        if(web->isChecked()&&hosts->currentText().isEmpty()){status->setText("내부망 주소 없음");return;}
        liveFull=full->isChecked();layout=draft;separate=true;screenId=screen->currentData().toString();activeWire=wired->isChecked();
        if(!validateLayout(layout).isEmpty()){status->setText("레이아웃 확인 필요");return;}
        width=size->currentData().toInt();height=width*9/16;
        if(layout.portrait) std::swap(width,height);
        fps=rate->currentText().toInt();
        QString tag="Local\\SJMV"+QUuid::createUuid().toString(QUuid::Id128);
        DWORD bytes=header+width*height*4+ring*8;
        mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,bytes,reinterpret_cast<LPCWSTR>(tag.utf16()));
        if(mapping) mem=static_cast<uint8_t*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,bytes));
        if(!mem){stop();status->setText("영상 버퍼 생성 실패");return;}
        bool strict=false;
        for(auto &t:layout.tiles)if(t.kind==TileKind::Tree||t.kind==TileKind::Sources)strict=true;
        for(auto &t:layout.tiles){
            auto *v=new VideoTile(t,false,this);
            v->hide();v->offscreen_=true;v->strictPreview_=strict;tiles.append(v);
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
        activeTag=tag;options=QJsonObject{{"tag",tag},{"width",width},{"height",height},{"fps",fps},
            {"mbps",mbps->value()},{"host",hosts->currentText()},{"port",port->value()},
            {"ndi",ndi->isChecked()?sender->text().trimmed():QString()},
            {"web",web->isChecked()},{"audio",sound},{"auto",adaptive->isChecked()},{"cells",cells}};
        attach();
        status->setText("연결 준비 중");
        network(ndi->isChecked(),web->isChecked());
    }
    friend class Outputs;
    QString key, screenId, activeTag,liveSender;
    QTabWidget *tabs=nullptr;
    bool liveFull=false;
    QLineEdit *title;
    QCheckBox *wired,*full,*locked,*follow,*cursor;
    QCheckBox *keep[3], *restore[3];
    QSpinBox *fontSize,*treeStart,*sourceStart;
    QComboBox *screen;
    QPointer<QWidget> projector;
    QPointer<QScreen> attached;
    obs_display_t *display=nullptr;
    std::atomic_bool drawing=false;
    bool activeWire=false,activeWeb=false,activeNdi=false,registered=false, directory=false;
    LayoutConfig draft,backup;
    QJsonObject options;
    PanelState panels;
    QHash<QString,QString> bindings;
    std::function<void(QJsonObject)> send;
    std::function<void()> applyRequest,stopRequest;
    static QString legacyIdentity(QScreen *s){
        if(!s)return {};
        return s->manufacturer()+"|"+s->model()+"|"+(s->serialNumber().isEmpty()?s->name():s->serialNumber());
    }
    static QString identity(QScreen *s){
        // Identical panels can share the same placeholder EDID serial number.
        DISPLAY_DEVICEW device{};
        device.cb=sizeof(device);
        MONITORINFOEXW info{};info.cbSize=sizeof(info);
        const auto origin=s->geometry().topLeft();
        const auto handle=MonitorFromPoint(POINT{origin.x(),origin.y()},MONITOR_DEFAULTTONULL);
        if(!handle||!GetMonitorInfoW(handle,&info))return legacyIdentity(s);

        if(EnumDisplayDevicesW(info.szDevice,0,&device,EDD_GET_DEVICE_INTERFACE_NAME)&&device.DeviceID[0])
            return legacyIdentity(s)+"|"+QString::fromWCharArray(device.DeviceID);
        return legacyIdentity(s)+"|"+QString::fromWCharArray(info.szDevice);
    }
    void refreshScreens(){
        QString selected=screen->currentData().toString();
        screen->clear();screen->addItem("모니터 지정","");
        int number=0;
        for(auto *s:QGuiApplication::screens())screen->addItem(QString("%1 · ").arg(++number)+s->name()+" "+s->model()+QString(" · %1×%2").arg(s->size().width()).arg(s->size().height()),identity(s));
        auto wanted=selected.isEmpty()?screenId:selected;
        if(!wanted.isEmpty()&&screen->findData(wanted)<0){
            QList<QScreen*> matches;
            for(auto *s:QGuiApplication::screens())if(legacyIdentity(s)==wanted)matches.append(s);
            if(matches.size()==1){
                if(screenId==wanted)screenId=identity(matches.first());
                wanted=identity(matches.first());
            }else screen->addItem(matches.isEmpty()?"연결 대기 · "+wanted.section('|',1,1):"동일 모델 · 모니터 재선택",wanted);
        }
        screen->setCurrentIndex(qMax(0,screen->findData(wanted)));
    }
    static void blit(void *data,uint32_t w,uint32_t h){
        auto *ch=static_cast<Wireless*>(data);
        if(!ch->drawing||!ch->target||!w||!h)return;
        auto *texture=gs_texrender_get_texture(ch->target);if(!texture)return;
        auto fit=QSize(ch->width,ch->height).scaled(int(w),int(h),Qt::KeepAspectRatio);
        gs_viewport_push();gs_projection_push();gs_matrix_push();gs_matrix_identity();
        gs_set_viewport((int(w)-fit.width())/2,(int(h)-fit.height())/2,fit.width(),fit.height());
        gs_ortho(0,float(ch->width),0,float(ch->height),-100,100);
        auto *effect=obs_get_base_effect(OBS_EFFECT_DEFAULT);
        gs_effect_set_texture(gs_effect_get_param_by_name(effect,"image"),texture);
        while(gs_effect_loop(effect,"Draw"))gs_draw_sprite(texture,0,ch->width,ch->height);
        gs_matrix_pop();gs_projection_pop();gs_viewport_pop();
    }
    void detach(){
        drawing=false;
        if(display){obs_display_remove_draw_callback(display,blit,this);obs_display_destroy(display);display=nullptr;}
        if(projector){projector->removeEventFilter(this);projector->hide();projector->deleteLater();projector=nullptr;}
        attached=nullptr;
    }
    bool eventFilter(QObject *o,QEvent *e)override{
        if(o==projector){
            if(e->type()==QEvent::Resize&&display){
                auto sz=projector->size()*projector->devicePixelRatioF();
                if(!sz.isEmpty())obs_display_resize(display,sz.width(),sz.height());
            }
            if(e->type()==QEvent::Close||(e->type()==QEvent::KeyPress&&static_cast<QKeyEvent*>(e)->key()==Qt::Key_Escape)){
                if(!locked->isChecked())QTimer::singleShot(0,this,[this]{wired->setChecked(false);activeWire=false;detach();if(!registered)stop();});
                e->ignore();return true;
            }
        }
        return QDialog::eventFilter(o,e);
    }
    void attach(){
        if(!running||!activeWire)return;
        QScreen *found=nullptr;
        for(auto *s:QGuiApplication::screens())if(identity(s)==screenId){
            if(found){found=nullptr;break;}found=s;
        }
        if(projector&&attached==found&&found&&projector->screen()==found)return;
        detach();if(!found)return;
        attached=found;
        projector=new QWidget(nullptr,Qt::Window|(liveFull?Qt::FramelessWindowHint:Qt::WindowTitleHint));
        projector->setObjectName("projector_"+key);
        projector->setWindowTitle(title->text()+" · "+Identity);
        projector->setAttribute(Qt::WA_NativeWindow);
        projector->setAttribute(Qt::WA_PaintOnScreen);
        projector->setAttribute(Qt::WA_NoSystemBackground);
        projector->setAttribute(Qt::WA_ShowWithoutActivating);
        projector->setScreen(found);
        auto geo=found->geometry();
        projector->setGeometry(liveFull?geo:geo.adjusted(55,60,-55,-60));
        if(cursor->isChecked())projector->setCursor(Qt::BlankCursor);
        if(liveFull)projector->showFullScreen();else projector->show();
        auto sz=projector->size()*projector->devicePixelRatioF();
        gs_init_data d{};d.cx=sz.width();d.cy=sz.height();d.format=GS_BGRA;d.zsformat=GS_ZS_NONE;
        d.window.hwnd=reinterpret_cast<void*>(projector->winId());
        display=obs_display_create(&d,0xff000000);
        if(!display){detach();status->setText("모니터 렌더링 실패");return;}
        projector->installEventFilter(this);
        // Hide immediately if Windows relocates the native window on hot unplug.
        connect(projector->windowHandle(),&QWindow::screenChanged,projector,[this,owner=projector](QScreen *s){
            if(!owner||owner!=projector||s==attached)return;
            if(liveFull||locked->isChecked()){
                owner->hide();
                QTimer::singleShot(0,this,[this,owner]{if(owner&&owner==projector)detach();});
            }
        });
        obs_display_add_draw_callback(display,blit,this);drawing=true;
    }
    void network(bool n,bool w,bool changing=false){
        if(n&&!activeNdi)liveSender=sender->text().trimmed();
        activeNdi=n;activeWeb=w;
        if(!w){qr->clear();token.clear();url->clear();clients->clear();}
        if(!n&&!w&&!changing){
            if(registered)send({{"cmd","stop"},{"id",key}});
            registered=false;
            if(!activeWire)stop();else status->setText("유선 전용");
            return;
        }
        auto msg=options;
        msg["cmd"]=registered?"change":"start";msg["id"]=key;
        msg["ndi"]=n?liveSender:QString();msg["web"]=w;msg["directory"]=directory;
        msg["name"]=title->text();registered=true;send(msg);
    }
    void receive(QJsonObject o){
        if(!registered||(!o["tag"].toString().isEmpty()&&o["tag"].toString()!=activeTag))return;
        if(o.contains("fault")){
            QString reason=o["fault"].toString();
            registered=activeWeb=activeNdi=false;
            if(!activeWire)stop();
            status->setText("출력 오류 · "+reason);return;
        }
        if(o.contains("web")){activeWeb=o["web"].toBool();activeNdi=o["ndi"].toBool();}
        if(!activeWeb)o.remove("link");

                if(o.contains("link")){
                    token=o["link"].toString();url->setText(token.section('#',0,0)+QStringLiteral("\n접속번호 ")+o["pin"].toString());
                    QPixmap pix;pix.loadFromData(QByteArray::fromBase64(o["qr"].toString().toLatin1()));
                    qr->setPixmap(pix.scaled(200,200,Qt::KeepAspectRatio,Qt::FastTransformation));
                }
                if(o.contains("status")) status->setText(o["status"].toString());
                if(o.contains("clients")){
                    QString selected=clients->currentItem()?clients->currentItem()->text().section(' ',0,0):QString();clients->clear();
                    for(auto c:o["clients"].toArray())clients->addItem(c.toString());
                    if(!selected.isEmpty()) for(int i=0;i<clients->count();i++) if(clients->item(i)->text().section(' ',0,0)==selected) clients->setCurrentRow(i);
                }
    }
    QJsonObject config(bool portable=false)const{
        QJsonArray k,a;for(int i=0;i<3;i++){k.append(keep[i]->isChecked());a.append(restore[i]->isChecked());}
        QJsonObject o{{"name",title->text()},{"sender",sender->text()},{"layout",toJson(draft)},{"keep",k},{"restore",a},
        {"full",full->isChecked()},{"locked",locked->isChecked()},{"cursor",cursor->isChecked()},{"font",fontSize->value()},
        {"follow",follow->isChecked()},{"tree",treeStart->value()},{"source",sourceStart->value()},
        {"ndi",ndi->isChecked()},{"web",web->isChecked()},{"wired",wired->isChecked()},
        {"audio",audio->isChecked()},{"labels",labels->isChecked()},{"pgm",pgm->isChecked()},{"pvw",pvw->isChecked()},
        {"rate",rate->currentIndex()},{"size",size->currentIndex()},{"auto",adaptive->isChecked()},{"mbps",mbps->value()}};
        if(!portable)o["screen"]=screen->currentData().toString();
        return o;
    }
    void load(QJsonObject o,bool portable=false){
        LayoutConfig c;if(!fromJson(o["layout"].toObject(),c))return;
        draft=c;mode->setText(QString("%1칸").arg(c.tiles.size()));
        title->setText(o["name"].toString().left(48));sender->setText(o["sender"].toString().left(64));
        auto k=o["keep"].toArray(),a=o["restore"].toArray();
        for(int i=0;i<3;i++){keep[i]->setChecked(k.at(i).toBool(true));restore[i]->setChecked(!portable&&a.at(i).toBool());}
        auto flag=[&](QCheckBox *b,const char *field){b->setChecked(o[field].toBool());};
        flag(ndi,"ndi");flag(web,"web");flag(wired,"wired");flag(full,"full");flag(locked,"locked");flag(cursor,"cursor");
        flag(follow,"follow");flag(audio,"audio");flag(labels,"labels");flag(pgm,"pgm");flag(pvw,"pvw");flag(adaptive,"auto");
        fontSize->setValue(o["font"].toInt(18));treeStart->setValue(o["tree"].toInt(1));sourceStart->setValue(o["source"].toInt(1));
        rate->setCurrentIndex(qBound(0,o["rate"].toInt(1),2));size->setCurrentIndex(qBound(0,o["size"].toInt(2),2));
        mbps->setValue(o["mbps"].toInt(6));screenId=portable?QString():o["screen"].toString();
        screen->clear();refreshScreens();
    }
    void buildOptions(QFormLayout *form,QFormLayout *policy){
        auto check=[](QString label,bool on){auto *c=new QCheckBox(label);c->setChecked(on);return c;};
        auto row=[&](QString label,std::initializer_list<QWidget*> widgets){
            auto *h=new QHBoxLayout;for(auto *w:widgets)h->addWidget(w);form->addRow(label,h);};
        title=new QLineEdit;title->setObjectName("channelName");title->setMaxLength(48);
        mode=new QLabel;mode->setProperty("sjMuted",true);
        form->addRow("채널 이름",title);form->addRow("현재 배치",mode);
        form->addRow(ui::section("유선 모니터"));
        wired=check("유선",false);wired->setObjectName("wired");screen=new QComboBox;screen->setObjectName("targetScreen");refreshScreens();form->addRow(wired,screen);
        full=check("전체 화면",true);locked=check("화면 잠금",true);cursor=check("커서 숨김",true);
        row("모니터",{full,locked,cursor});
        for(int i=0;i<3;i++){
            QString name=QStringList{"유선","NDI","WebRTC"}[i];
            keep[i]=check(name,true);restore[i]=check(name,i==0);
        }
        policy->addRow(ui::section("출력 유지와 복원"));
        auto *keepRow=new QHBoxLayout,*resumeRow=new QHBoxLayout;
        for(int i=0;i<3;i++){keepRow->addWidget(keep[i]);resumeRow->addWidget(restore[i]);}
        policy->addRow("창을 닫을 때 유지",keepRow);policy->addRow("OBS 시작 시 복원",resumeRow);
        form->addRow(ui::section("PD 화면 · 장면 트리와 소스 목록"));
        fontSize=new QSpinBox;fontSize->setRange(14,32);fontSize->setValue(18);
        treeStart=new QSpinBox;sourceStart=new QSpinBox;
        for(auto *b:{treeStart,sourceStart})b->setRange(1,9999);
        follow=check("프리뷰 자동 추적",true);
        row("글자 크기",{fontSize,follow});
        row("첫 표시 행",{new QLabel("트리"),treeStart,new QLabel("소스"),sourceStart});
    }


public:
    Wireless(QWidget *parent,LayoutConfig &config):QDialog(parent),local(config){
        setWindowTitle("SJ-Multiview · 채널 설정");
        auto *outer=new QVBoxLayout(this);
        ui::decorate(this,outer,"채널 설정");
        ui::fit(this,585,652);
        tabs=new QTabWidget;outer->addWidget(tabs,1);
        auto page=[this](QString name){
            auto *scroll=new QScrollArea;
            auto *content=new QWidget;content->setProperty("sjPage",true);
            auto *f=new QFormLayout(content);f->setSpacing(10);f->setContentsMargins(12,12,12,12);
            f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            f->setRowWrapPolicy(QFormLayout::WrapLongRows);
            scroll->setWidgetResizable(true);scroll->setWidget(content);
            tabs->addTab(scroll,name);return f;
        };
        auto *screenForm=page("화면");
        auto *form=page("송출");
        auto *access=page("접속 · QR");
        auto *policy=page("자동 복원");
        buildOptions(screenForm,policy);
        auto *note=new QLabel("유선 모니터를 분리하면 해당 화면의 출력을 보류합니다. 같은 모니터를 다시 연결하면 출력이 복원됩니다.");
        note->setWordWrap(true);note->setProperty("sjMuted",true);policy->addRow(note);
        form->addRow(ui::section("네트워크 출력"));
        ndi=new QCheckBox("NDI");sender=new QLineEdit("SJ-Multiview");form->addRow(ndi,sender);
        web=new QCheckBox("WebRTC");web->setObjectName("web");hosts=new QComboBox;hosts->setObjectName("webHost");
        for(auto a:QNetworkInterface::allAddresses())
            if(a.protocol()==QAbstractSocket::IPv4Protocol && (a.isInSubnet(QHostAddress("192.168.0.0"),16)||
                a.isInSubnet(QHostAddress("10.0.0.0"),8)||a.isInSubnet(QHostAddress("172.16.0.0"),12))) hosts->addItem(a.toString());
        form->addRow(web,hosts);
        port=new QSpinBox;port->setRange(1024,65535);port->setValue(8585);form->addRow("웹 포트",port);
        form->addRow(ui::section("영상 및 음성"));
        size=new QComboBox;for(int w:{960,1280,1920}) size->addItem(QString("%1 × %2 · 자동 회전").arg(w).arg(w*9/16),w);
        size->setCurrentIndex(2);form->addRow("해상도",size);
        rate=new QComboBox;rate->addItems({"15","30","60"});rate->setCurrentIndex(1);
        form->addRow("프레임 (FPS)",rate);
        mbps=new QSpinBox;mbps->setRange(1,20);mbps->setValue(6);mbps->setSuffix(" Mbps");
        adaptive=new QCheckBox("자동 화질");adaptive->setChecked(true);form->addRow(adaptive,mbps);
        auto *opts=new QHBoxLayout;
        for(auto *b:{labels=new QCheckBox("이름"),pgm=new QCheckBox("PGM"),pvw=new QCheckBox("PVW"),audio=new QCheckBox("음성")})
            {opts->addWidget(b);b->setChecked(b!=audio);}
        form->addRow("표시 및 오디오",opts);
        auto *apply=new QPushButton("송출 시작 / 다시 적용"),*end=new QPushButton("정지");
        apply->setObjectName("applyChannel");ui::role(apply,"primary");ui::role(end,"stop");
        auto *foot=new QHBoxLayout;
        auto *closeButton=new QPushButton("닫기");
        connect(closeButton,&QPushButton::clicked,this,&QWidget::close);
        foot->addWidget(end);foot->addStretch();foot->addWidget(closeButton);foot->addWidget(apply);
        status=new QLabel("송출 정지");status->setWordWrap(true);status->setMinimumWidth(360);
        status->setTextFormat(Qt::PlainText);status->setProperty("sjState",true);
        outer->addWidget(status);outer->addLayout(foot);
        access->addRow(ui::section("WebRTC 접속"));
        auto *hint=new QLabel("WebRTC를 선택하고 송출을 시작하면 QR코드와 접속번호가 표시됩니다.");
        hint->setWordWrap(true);hint->setProperty("sjMuted",true);access->addRow(hint);
        qr=new QLabel;url=new QLabel;url->setObjectName("webAddress");url->setTextInteractionFlags(Qt::TextSelectableByMouse);
        auto *copy=new QPushButton("접속 링크 복사");
        qr->setAlignment(Qt::AlignCenter);access->addRow(qr);access->addRow(copy,url);
        access->addRow(ui::section("시청 기기"));
        clients=new QListWidget;clients->setMaximumHeight(70);access->addRow(clients);
        auto *kick=new QPushButton("선택 IP 차단");ui::role(kick,"stop");access->addRow(kick);
        kick->setEnabled(false);
        connect(clients,&QListWidget::currentRowChanged,kick,[kick](int i){kick->setEnabled(i>=0);});
        connect(copy,&QPushButton::clicked,this,[this]{QApplication::clipboard()->setText(token);});
        connect(kick,&QPushButton::clicked,this,[this]{
            if(auto *item=clients->currentItem())send({{"cmd","block"},{"id",key},{"ip",item->text().section(' ',0,0)}});
        });
        connect(apply,&QPushButton::clicked,this,[this]{applyRequest();});
        connect(end,&QPushButton::clicked,this,[this]{stopRequest();});
        connect(&monitor,&QTimer::timeout,this,[this]{tick();});
    }
    ~Wireless()override{stop();}
};
}
