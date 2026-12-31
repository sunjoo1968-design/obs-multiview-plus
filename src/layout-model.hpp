#pragma once
#include "display-rate.hpp"
#include <QJsonObject>
#include <QString>
#include <QVector>
#include <QSize>

namespace mv {
inline QSize fitCanvas(int width,int height,bool portrait) {
    const double ratio = portrait ? 9.0/16 : 16.0/9;
    int h=qMax(1,height),w=qMax(1,qRound(h*ratio));
    if(w>width){w=qMax(1,width);h=qMax(1,qRound(w/ratio));}
    return {w,h};
}
enum class TileKind { Program, Preview, Scene, Source, Stats, Empty, Clock, Resources, Tree, Sources };
struct TileConfig {
    TileKind kind = TileKind::Empty;
    QString uuid;
    QString label;
    QString tallyUuid;
    int x = 0, y = 0, w = 1, h = 1;
    QString binding;
};
struct LayoutConfig {
    bool portrait = false;
    bool showNames = true;
    bool clickSwitch = false;
    bool doubleClickTransition = false;
    int columns = 4, rows = 4;
    QVector<TileConfig> tiles;
    Performance performance = Performance::Balanced;
    int auxiliaryFps = 15;
};
LayoutConfig defaultLayout();
LayoutConfig presetLayout(QString id, bool portrait);
QString validateLayout(const LayoutConfig &config);
bool swapLayoutTiles(LayoutConfig &config, int from, int to);
QJsonObject toJson(const LayoutConfig &config);
bool fromJson(const QJsonObject &object, LayoutConfig &config, QString *error = nullptr);
}
