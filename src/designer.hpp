#include "sj-ui.hpp"
#pragma once
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QMouseEvent>
#include <QSaveFile>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QPushButton>
#include <QComboBox>
#include <QSpinBox>
#include <QLineEdit>
#include <QJsonDocument>
#include <QCheckBox>
#include <QLabel>
#include "layout-model.hpp"
namespace mv {
inline const QStringList kinds={"프로그램","프리뷰","장면","소스 / 카메라","통계","빈칸","시계","CPU / GPU","장면 트리","프리뷰 소스 목록"};
inline LayoutConfig makeOutput(int n,const LayoutConfig &local){
    LayoutConfig c;c.tiles.clear();c.columns=10;c.rows=10;
    using K=TileKind;
    auto add=[&](K k,int x,int y,int w,int h){TileConfig t;t.kind=k;t.x=x;t.y=y;t.w=w;t.h=h;c.tiles.append(t);};
    if(n==0){add(K::Tree,0,0,2,10);add(K::Sources,2,0,2,10);add(K::Preview,4,0,3,10);add(K::Program,7,0,3,10);}
    else if(n==1||n==2){
        c.portrait=n==2;
        add(K::Preview,0,0,n==2?10:5,n==2?3:5);add(K::Program,n==2?0:5,n==2?3:0,n==2?10:5,n==2?3:5);
        add(K::Tree,0,n==2?6:5,5,n==2?4:5);add(K::Sources,5,n==2?6:5,5,n==2?4:5);
    }else if(n==3||n==4){add(n==3?K::Preview:K::Tree,0,0,5,10);add(n==3?K::Program:K::Sources,5,0,5,10);}
    else if(n==5||n==6)add(n==5?K::Program:K::Preview,0,0,10,10);
    else if(n>=7&&n<=9){
        c.columns=(n-5)*4;c.rows=8;
        QVector<TileConfig> cams;
        for(auto t:local.tiles)if(t.kind==K::Source||t.kind==K::Scene)cams.append(t);
        for(int i=0;i<(n-5)*2;i++){
            auto t=cams.value(i);t.x=i%(n-5)*4;t.y=i/(n-5)*4;t.w=t.h=4;c.tiles.append(t);
        }
    }else if(n==10)add(K::Empty,0,0,10,10);
    else return local;
    return c;
}
inline bool storeFile(QString path,QJsonObject obj){
    QSaveFile f(path);auto b=QJsonDocument(obj).toJson();
    return f.open(QIODevice::WriteOnly)&&f.write(b)==b.size()&&f.commit();
}
inline QJsonObject readFile(QString path){
    QFile f(path);if(!f.open(QIODevice::ReadOnly)||f.size()>2000000)return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}
inline void payload(TileConfig &a,const TileConfig &b){
    auto g=a;a=b;a.x=g.x;a.y=g.y;a.w=g.w;a.h=g.h;
}
class Board:public QWidget{
public:
    LayoutConfig c;
    int current=0,edge=-1;
    QVector<LayoutConfig> past,future;
    std::function<void()> sync;
    Board(){setMinimumSize(520,340);setMouseTracking(true);}
    QRect box(const TileConfig &t)const{
        int x=t.x*width()/c.columns,y=t.y*height()/c.rows;
        return {x,y,(t.x+t.w)*width()/c.columns-x,(t.y+t.h)*height()/c.rows-y};
    }
    int hit(QPoint pos){for(int i=0;i<c.tiles.size();i++)if(box(c.tiles[i]).contains(pos))return i;return -1;}
    void change(LayoutConfig next){
        if(next.tiles.size()>16||next.tiles.empty())return;
        past.append(c);if(past.size()>80)past.removeFirst();future.clear();c=next;refresh();
    }
    void refresh(){current=qBound(0,current,int(c.tiles.size()-1));sync();update();}
    void history(bool undo){auto &a=undo?past:future;if(a.isEmpty())return;(undo?future:past).append(c);c=a.takeLast();refresh();}
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.fillRect(rect(),QColor("#11161c"));
        for(int i=0;i<c.tiles.size();i++){
            auto t=c.tiles[i];auto r=box(t).adjusted(2,2,-2,-2);
            p.fillRect(r,QColor(i==current?"#233e68":"#262f3d"));
            if(t.kind==TileKind::Program||t.kind==TileKind::Preview)
                p.fillRect(r.x(),r.y(),r.width(),5,QColor(t.kind==TileKind::Program?"#e64558":"#24bd83"));
            p.setPen(QPen(QColor(i==current?"#4ea4ff":"#526174"),2));p.drawRect(r);p.setPen(Qt::white);
            QString s=kinds.value(int(t.kind))+"\n"+(t.label.isEmpty()?t.binding:t.label);
            p.drawText(r,Qt::AlignCenter|Qt::TextWordWrap,s);
        }
    }
    void mousePressEvent(QMouseEvent *e)override{
        auto pt=e->position().toPoint();int i=hit(pt);if(i<0)return;
        current=i;auto r=box(c.tiles[i]);
        edge=pt.x()>r.right()-8?0:pt.y()>r.bottom()-8?1:-1;refresh();
    }
    void mouseMoveEvent(QMouseEvent *e)override{
        auto pt=e->position().toPoint();int i=hit(pt);if(i<0)return;auto r=box(c.tiles[i]);
        setCursor(pt.x()>r.right()-8?Qt::SizeHorCursor:pt.y()>r.bottom()-8?Qt::SizeVerCursor:Qt::OpenHandCursor);
    }
    void mouseReleaseEvent(QMouseEvent *e)override{
        auto pt=e->position().toPoint();int i=hit(pt);auto n=c;auto &t=n.tiles[current];
        if(edge<0){
            if(i<0||i==current)return;
            payload(t,c.tiles[i]);payload(n.tiles[i],c.tiles[current]);current=i;
        }else{
            int limit=edge?c.rows:c.columns;
            int old=edge?t.y+t.h:t.x+t.w;
            if(old==limit)return;
            int dest=qBound(1,qRound(edge?double(pt.y())*limit/height():double(pt.x())*limit/width()),limit-1);
            if(old==dest)return;
            for(auto &b:n.tiles){
                int &x=edge?b.y:b.x,&w=edge?b.h:b.w;
                if(x==old){w+=old-dest;x=dest;}else if(x+w==old)w+=dest-old;
                if(w<1)return;
            }
        }
        change(n);
    }
    void split(bool horizontal,bool duplicate){
        auto n=c;auto &t=n.tiles[current];int &len=horizontal?t.w:t.h;
        if(len<2){
            int &total=horizontal?n.columns:n.rows;
            if(total>8)return;
            total*=2;
            for(auto &b:n.tiles){if(horizontal){b.x*=2;b.w*=2;}else{b.y*=2;b.h*=2;}}
        }
        auto b=t;len/=2;
        if(horizontal){b.x+=len;b.w-=len;}else{b.y+=len;b.h-=len;}
        if(!duplicate)payload(b,TileConfig{});
        n.tiles.append(b);change(n);
    }
    void merge(){
        auto n=c;auto &a=n.tiles[current];
        for(int i=0;i<n.tiles.size();i++){
            auto b=n.tiles[i];
            if(b.y==a.y&&b.h==a.h&&b.x==a.x+a.w)a.w+=b.w;
            else if(b.x==a.x&&b.w==a.w&&b.y==a.y+a.h)a.h+=b.h;
            else continue;
            n.tiles.removeAt(i);change(n);return;
        }
    }
};
class Designer:public QDialog {
public:
    Board *board=new Board;
    Designer(QWidget *p,LayoutConfig draft,const LayoutConfig &local,QVector<LayoutConfig> copies):QDialog(p){
        setWindowTitle(QString("출력 배치 편집 · ")+Identity);
        auto *v=new QVBoxLayout(this);
        ui::decorate(this,v,"출력 레이아웃 편집");ui::fit(this,960,710);
        auto *top=new QHBoxLayout;v->addLayout(top);
        top->addWidget(new QLabel("기본 배치"));auto *presets=new QComboBox;
        presets->addItems({"PD 기본 · 4열","PD 가로","PD 세로","영상 2분할","장면 관리","프로그램","프리뷰","카메라 4","카메라 6","카메라 8","빈 화면","운영자 화면"});
        for(int i=0;i<copies.size();i++)presets->addItem(QString("CH %1 복사").arg(i+1));top->addWidget(presets);
        auto button=[&](QHBoxLayout *l,QString text,auto cb){
            auto *b=new QPushButton(text);b->setAutoDefault(false);if(text=="비우기")ui::role(b,"stop");l->addWidget(b);connect(b,&QPushButton::clicked,this,cb);};
        button(top,"불러오기",[=]{int i=presets->currentIndex();board->change(i>=12?copies[i-12]:makeOutput(i,local));});
        button(top,"실행 취소",[=]{board->history(true);});button(top,"다시 실행",[=]{board->history(false);});
        auto *portrait=new QCheckBox("세로");top->addWidget(portrait);
        v->addWidget(board,1);board->c=draft;
        auto *opts=new QHBoxLayout;v->addLayout(opts);opts->addWidget(new QLabel("선택한 칸"));
        auto *kind=new QComboBox;kind->addItems(kinds);opts->addWidget(kind);
        auto *source=new QComboBox;source->setMinimumWidth(170);opts->addWidget(source,1);
        auto *label=new QLineEdit;label->setPlaceholderText("표시 이름");opts->addWidget(label);
        board->sync=[=]{
            auto t=board->c.tiles[board->current];kind->setCurrentIndex(int(t.kind));label->setText(t.label);
            portrait->setChecked(board->c.portrait);
            source->clear();source->addItem("대상 선택","");
            bool scene=t.kind==TileKind::Scene;source->setEnabled(scene||t.kind==TileKind::Source);
            if(!source->isEnabled())return;
            auto add=[](void *ctx,obs_source_t *s){
                auto *box=static_cast<QComboBox*>(ctx);auto id=PanelState::id(s);
                if(box->findData(id)<0)box->addItem(PanelState::name(s),id);return true;};
            obs_enum_scenes(add,source);if(!scene)obs_enum_sources(add,source);
            int idx=source->findData(t.uuid);source->setCurrentIndex(qMax(0,idx));
        };
        connect(portrait,&QCheckBox::clicked,this,[=](bool on){auto n=board->c;n.portrait=on;board->change(n);});
        connect(kind,&QComboBox::activated,this,[=](int i){auto n=board->c;TileConfig t;t.kind=TileKind(i);payload(n.tiles[board->current],t);board->change(n);});
        connect(source,&QComboBox::activated,this,[=](int i){auto n=board->c;auto &t=n.tiles[board->current];t.uuid=source->itemData(i).toString();t.binding=i?source->itemText(i):QString();board->change(n);});
        connect(label,&QLineEdit::editingFinished,this,[=]{auto n=board->c;auto &t=n.tiles[board->current];if(t.label!=label->text()){t.label=label->text();board->change(n);}});
        auto *bar=new QHBoxLayout;v->addLayout(bar);
        button(bar,"좌우 분할",[=]{board->split(true,false);});button(bar,"상하 분할",[=]{board->split(false,false);});
        button(bar,"복제",[=]{board->split(board->c.tiles[board->current].w>1,true);});
        button(bar,"병합 → / ↓",[=]{board->merge();});button(bar,"비우기",[=]{kind->activated(5);});
        bar->addStretch();button(bar,"배치 저장",[=]{auto path=QFileDialog::getSaveFileName(this,"배치 저장",{},"JSON (*.json)");if(!path.isEmpty()&&!storeFile(path,toJson(board->c)))QMessageBox::warning(this,"저장","쓰기 실패");});
        button(bar,"배치 열기",[=]{auto path=QFileDialog::getOpenFileName(this,"배치 열기",{},"JSON (*.json)");LayoutConfig c;QString e;if(path.isEmpty())return;if(fromJson(readFile(path),c,&e))board->change(c);else QMessageBox::warning(this,"배치",e);});
        v->addWidget(new QLabel("칸을 끌어 교환 · 오른쪽/아래 경계 크기 조절 · 최대 16칸"));
        auto *box=new QDialogButtonBox(QDialogButtonBox::Apply|QDialogButtonBox::Cancel);v->addWidget(box);
        box->button(QDialogButtonBox::Apply)->setText("배치 적용");
        box->button(QDialogButtonBox::Cancel)->setText("취소");
        ui::role(box->button(QDialogButtonBox::Apply),"primary");
        connect(box,&QDialogButtonBox::rejected,this,&QDialog::reject);
        connect(box->button(QDialogButtonBox::Apply),&QPushButton::clicked,this,[=]{auto e=validateLayout(board->c);if(e.isEmpty())accept();else QMessageBox::warning(this,"배치 확인",e);});
        board->refresh();
    }
};
}
