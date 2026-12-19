#pragma once
#include <QTreeView>
#include <QDockWidget>
#include <QPainter>
#include <QScreen>
#include <QWindow>
#include <QPointer>
#include <QApplication>
#include <obs-module.h>
#include <obs-frontend-api.h>
namespace mv {
struct PanelLine {
    QString name,uuid;
    QColor color;
    int depth=0;
    bool visible=true,locked=false;
};
struct PanelState {
    QVector<PanelLine> tree,items;
    QString preview,program,pName,gName;
    static QString id(obs_source_t *s){return s?QString::fromUtf8(obs_source_get_uuid(s)):QString();}
    static QString name(obs_source_t *s){return s?QString::fromUtf8(obs_source_get_name(s)):QString();}
    void walk(QAbstractItemModel *m,QModelIndex parent={},int depth=0){
        if(depth>32)return;
        for(int i=0;i<m->rowCount(parent);++i){
            auto idx=m->index(i,0,parent);
            QString uuid=idx.data(Qt::UserRole+2).toString();
            tree.append(PanelLine{(uuid.isEmpty()?QStringLiteral("▾ "):QString())+idx.data().toString(),uuid,QColor(idx.data(Qt::UserRole+6).toString()),depth});
            walk(m,idx,depth+1);
        }
    }
    void sources(obs_scene_t *scene,int level=0,bool visible=true){
        if(!scene||level>24)return;
        QVector<obs_sceneitem_t*> ordered;
        obs_scene_enum_items(scene,[](obs_scene_t*,obs_sceneitem_t *it,void *ptr){
            obs_sceneitem_addref(it);
            static_cast<QVector<obs_sceneitem_t*>*>(ptr)->append(it);return true;
        },&ordered);
        for(auto i=ordered.crbegin();i!=ordered.crend();++i){
            auto *it=*i;auto *s=obs_sceneitem_get_source(it);
            bool group=obs_sceneitem_is_group(it),shown=visible&&obs_sceneitem_visible(it);
            items.append(PanelLine{(group?QStringLiteral("▾ "):QString())+name(s),{},{},level,shown,obs_sceneitem_locked(it)});
            if(group)sources(obs_sceneitem_group_get_scene(it),level+1,shown);
            obs_sceneitem_release(it);
        }
    }
    void update(){
        tree.clear();items.clear();
        auto *g=obs_frontend_get_current_scene();
        auto *p=obs_frontend_preview_program_mode_active()?obs_frontend_get_current_preview_scene():nullptr;
        preview=id(p);program=id(g);pName=name(p);gName=name(g);
        if(p)sources(obs_scene_from_source(p));
        obs_source_release(p);obs_source_release(g);
        auto *w=static_cast<QWidget*>(obs_frontend_get_main_window());
        auto *dock=w?w->findChild<QDockWidget*>("scene_anchor_dock"):nullptr;
        if(dock)if(auto *v=dock->findChild<QTreeView*>())if(v->model())walk(v->model());
        if(tree.isEmpty()){
            obs_frontend_source_list list{};
            obs_frontend_get_scenes(&list);
            for(size_t i=0;i<list.sources.num;i++){
                auto *s=list.sources.array[i];tree.append(PanelLine{name(s),id(s),{}});
            }
            obs_frontend_source_list_free(&list);
        }
    }
    QString signature()const{
        QString s=preview+program+pName+gName;
        for(auto *rows:{&tree,&items})for(auto &a:*rows)s+=a.name+a.uuid+a.color.name()+QString::number(a.depth*4+2*a.visible+a.locked)+"|";
        return s;
    }
    void draw(QPainter &p,QRect r,bool scenes,int fontSize,bool follow,int offset){
        auto &rows=scenes?tree:items;
        p.fillRect(r,QColor("#171b23"));
        auto f=p.font();f.setPixelSize(fontSize);f.setBold(true);p.setFont(f);
        int h=p.fontMetrics().height()+9;
        QRect bar(r.x(),r.y(),r.width(),h+3);
        p.fillRect(bar,QColor("#29303c"));p.setPen(Qt::white);
        QString heading=scenes?"장면 트리":("소스 목록 · "+(pName.isEmpty()?QString("프리뷰 없음"):pName));
        p.drawText(bar.adjusted(8,0,-6,0),Qt::AlignVCenter,p.fontMetrics().elidedText(heading,Qt::ElideRight,qMax(1,r.width()-14)));
        int count=qMax(1,(r.height()-bar.height())/h);
        if(scenes&&follow&&!preview.isEmpty())for(int i=0;i<rows.size();i++)if(rows[i].uuid==preview){offset=i-count/2;break;}
        offset=qBound(0,offset,qMax(0,int(rows.size())-count));
        f.setBold(false);p.setFont(f);
        for(int i=offset;i<rows.size()&&i<offset+count;i++){
            auto &a=rows[i];QRect line(r.x()+2,bar.bottom()+1+(i-offset)*h,r.width()-4,h);
            bool pv=!a.uuid.isEmpty()&&a.uuid==preview,pg=!a.uuid.isEmpty()&&a.uuid==program;
            if(pv||pg)p.fillRect(line,QColor(pg?"#ae2736":"#12704c"));
            else if(i%2)p.fillRect(line,QColor("#202530"));
            if(pv&&pg)p.fillRect(line.left(),line.top(),5,h,QColor("#1ad477"));
            p.setPen(pv||pg?Qt::white:a.color.isValid()?a.color:a.visible?QColor("#ebeff6"):QColor("#818898"));
            QString prefix=scenes?QString():(a.visible?"●  ":"○  ");
            QString suffix=pg?(pv?"PGM/PVW":"PGM"):pv?"PVW":a.locked?"🔒":"";
            int right=p.fontMetrics().horizontalAdvance(suffix)+10;
            p.drawText(line.adjusted(0,0,-5,0),Qt::AlignRight|Qt::AlignVCenter,suffix);
            auto area=line.adjusted(8+a.depth*14,0,-right,0);
            p.drawText(area,Qt::AlignVCenter,p.fontMetrics().elidedText(prefix+a.name,Qt::ElideRight,qMax(0,area.width())));
        }
        if(rows.size()>count){
            p.setPen(QColor("#b9ccdd"));
            p.drawText(bar.adjusted(0,0,-6,0),Qt::AlignRight|Qt::AlignVCenter,QString("%1/%2").arg(offset+1).arg(rows.size()));
        }
    }
};
}
