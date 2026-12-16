#include "layout-model.hpp"
#include "settings-dialog.hpp"
#include "video-tile.hpp"
#include "version.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/bmem.h>

#include <QAction>
#include <QAbstractItemView>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QSaveFile>
#include <QScreen>
#include <QToolBar>
#include <QTimer>
#include "controller-link.hpp"
#include <QLabel>
#include <QStatusBar>

OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_version(void) { return MV_VERSION; }
MODULE_EXPORT const char *obs_module_author(void) { return "SunjooAn"; }
MODULE_EXPORT uint32_t sunjoo_obs_link_contract(void) { return 2; }
MODULE_EXPORT const char *obs_module_description(void)
{
	return "Custom native multiview with flexible layouts and visibility tally";
}
MODULE_EXPORT const char *obs_module_name(void) { return mv::WindowTitle; }

namespace {
QString settingsPath()
{
	char *path = obs_module_config_path("layout.json");
	QString result = QString::fromUtf8(path ? path : "");
	bfree(path);
	return result;
}

bool writeLayout(const QString &path, const mv::LayoutConfig &config)
{
	if (path.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath()))
		return false;
	QSaveFile file(path);
	const QByteArray bytes = QJsonDocument(mv::toJson(config)).toJson();
	return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool readLayout(const QString &path, mv::LayoutConfig &config, QString *error)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		*error = file.errorString();
		return false;
	}
	if (file.size() > 1024 * 1024) {
		*error = QStringLiteral("설정 파일이 너무 큽니다.");
		return false;
	}
	QJsonParseError parseError;
	const auto doc = QJsonDocument::fromJson(file.readAll(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		*error = QStringLiteral("올바른 JSON 설정 파일이 아닙니다.");
		return false;
	}
	return mv::fromJson(doc.object(), config, error);
}

class Canvas final : public QWidget {
public:
	explicit Canvas(QWidget *parent) : QWidget(parent)
	{
		setStyleSheet(QStringLiteral("background: #080a0c;"));
		setMinimumSize(240, 240);
        refreshTimer.setInterval(200);
        connect(&refreshTimer, &QTimer::timeout, this, [this] {
            mv::VideoTile::refreshVideos(tiles);
        });
	}
	void apply(const mv::LayoutConfig &config)
	{
		for (auto *tile : tiles)
			delete tile;
		tiles.clear();
		layout = config;
		for (const auto &entry : layout.tiles) {
			auto *tile = new mv::VideoTile(entry, layout.showNames, this);
			tile->setClickOptions(layout.clickSwitch, layout.doubleClickTransition);
			tiles.push_back(tile);
			tile->show();
		}
		arrange();
	}
	const auto &linkedTiles() const { return tiles; }
    void suspend() { for (auto *tile : tiles) tile->suspend(); }
	void resume() { for (auto *tile : tiles) tile->resume(); }
protected:
	void showEvent(QShowEvent *event) override { QWidget::showEvent(event); refreshTimer.start(); }
    void hideEvent(QHideEvent *event) override { refreshTimer.stop(); QWidget::hideEvent(event); }
    void resizeEvent(QResizeEvent *event) override { QWidget::resizeEvent(event); arrange(); }
private:
	void arrange()
	{
		const double aspect = layout.portrait ? 9.0 / 16.0 : 16.0 / 9.0;
		int cw = width();
		int ch = qRound(cw / aspect);
		if (ch > height()) { ch = height(); cw = qRound(ch * aspect); }
		const int ox = (width() - cw) / 2, oy = (height() - ch) / 2;
		for (int i = 0; i < tiles.size(); ++i) {
			const auto &cell = layout.tiles[i];
			int left = ox + cell.x * cw / layout.columns;
			int top = oy + cell.y * ch / layout.rows;
			int right = ox + (cell.x + cell.w) * cw / layout.columns;
			int bottom = oy + (cell.y + cell.h) * ch / layout.rows;
			tiles[i]->setGeometry(left, top, right - left, bottom - top);
		}
	}
	mv::LayoutConfig layout = mv::defaultLayout();
	QTimer refreshTimer;
    QVector<mv::VideoTile *> tiles;
};

class MultiviewWindow final : public QMainWindow {
public:
	MultiviewWindow() : QMainWindow(nullptr)
	{
		setWindowTitle(QString::fromUtf8(mv::WindowTitle));
		auto *identity = new QLabel(QString::fromUtf8(mv::Identity), this);
		identity->setObjectName("creatorVersionLabel");
		identity->setTextFormat(Qt::PlainText); identity->setStyleSheet("font-size: 11px;");
		statusBar()->setSizeGripEnabled(false);
		statusBar()->addPermanentWidget(identity);
		resize(1280, 780);
		config = mv::defaultLayout();
		QString error;
		if (QFile::exists(settingsPath()) && !readLayout(settingsPath(), config, &error))
			blog(LOG_WARNING, "[multiview-plus] Config load failed: %s", error.toUtf8().constData());
		canvas = new Canvas(this);
		setCentralWidget(canvas);
		toolbar = addToolBar(QStringLiteral("멀티뷰"));
		toolbar->setMovable(false);
        meBox=new QComboBox(toolbar);
        meBox->setObjectName("sjMe");
        meBox->addItem("기존 레이아웃");
        toolbar->addWidget(meBox);
        arm=toolbar->addAction("클릭 전환");
        arm->setCheckable(true);
        arm->setEnabled(false);
        connect(meBox,&QComboBox::currentIndexChanged,this,[this]{arm->setChecked(false);syncLink();});
        auto *timer=new QTimer(this);
        connect(timer,&QTimer::timeout,this,[this]{syncLink();});
        timer->start(400);
		auto *settings = toolbar->addAction(QStringLiteral("레이아웃 설정"));
		connect(settings, &QAction::triggered, this, [this] { edit(); });
		auto *save = toolbar->addAction(QStringLiteral("프리셋 내보내기"));
		connect(save, &QAction::triggered, this, [this] {
			auto path = QFileDialog::getSaveFileName(this, QStringLiteral("레이아웃 저장"), "multiview.json", "JSON (*.json)");
			if (!path.isEmpty() && !writeLayout(path, config)) warn(QStringLiteral("설정 파일을 저장하지 못했습니다."));
		});
		auto *load = toolbar->addAction(QStringLiteral("프리셋 가져오기"));
		connect(load, &QAction::triggered, this, [this] {
			auto path = QFileDialog::getOpenFileName(this, QStringLiteral("레이아웃 열기"), {}, "JSON (*.json)");
			if (path.isEmpty()) return;
			auto candidate = config;
			QString error;
			if (!readLayout(path, candidate, &error)) { warn(error); return; }
			apply(candidate);
		});
		toolbar->addSeparator();
		monitors = new QComboBox(toolbar);
		toolbar->addWidget(monitors);
		refreshMonitors();
		auto *fullscreen = toolbar->addAction(QStringLiteral("전체 화면"));
		connect(fullscreen, &QAction::triggered, this, [this] { enterFullscreen(); });
		connect(qApp, &QGuiApplication::screenAdded, this, [this](QScreen *) { refreshMonitors(); });
		connect(qApp, &QGuiApplication::screenRemoved, this, [this](QScreen *) {
			if (isFullScreen()) leaveFullscreen();
			refreshMonitors();
		});
		setContextMenuPolicy(Qt::CustomContextMenu);
		connect(this, &QWidget::customContextMenuRequested, this, [this](QPoint pos) {
			QMenu menu(this);
			menu.addAction(QStringLiteral("레이아웃 설정"), this, [this] { edit(); });
			menu.addAction(QStringLiteral("창 모드 (Esc)"), this, [this] { leaveFullscreen(); });
			menu.addAction(QStringLiteral("닫기"), this, [this] { close(); });
			menu.exec(mapToGlobal(pos));
		});
	}
	bool initialized = false;
QComboBox *meBox=nullptr;
QAction *arm=nullptr;
QByteArray snapshot, layoutKey, route;
void syncLink(){
    if(!initialized || !isVisible())return;
    auto state=linkview::controller();
    auto banks=state["banks"].toArray();
    int me=meBox->currentIndex()-1;
    {
        QSignalBlocker block(meBox);
        while(meBox->count()>banks.size()+1)meBox->removeItem(meBox->count()-1);
        for(int n=0;n<banks.size();++n){
            auto obj=banks[n].toObject();
            int g=obj["group"].toInt();
            QString name=obj["label"].toString()+" · "+(g?QString(QChar('A'+g-1)):"독립");
            if(meBox->count()<=n+1)meBox->addItem(name);
            else if(meBox->itemText(n+1)!=name)meBox->setItemText(n+1,name);
        }
        if(me>=banks.size()){meBox->setCurrentIndex(0);me=-1;arm->setChecked(false);}
    }
    arm->setEnabled(me>=0);
    if(me<0){
        if(!layoutKey.isEmpty()){canvas->apply(config);layoutKey.clear();statusBar()->clearMessage();}
        return;
    }
    auto bank=banks[me].toObject();
    auto cams=bank["cameras"].toArray();
    auto selected=bank["selected"].toInt();
        QByteArray nextRoute=state["linked"].toBool()?"group":"single";
    for(auto row:banks)nextRoute+=":"+QByteArray::number(row.toObject()["group"].toInt());
    if(route!=nextRoute){route=nextRoute;arm->setChecked(false);}
    snapshot=QJsonDocument(state).toJson(QJsonDocument::Compact);
    mv::LayoutConfig grid;
    int count=int(cams.size());
    grid.columns=std::max(1,int(std::ceil(std::sqrt(count))));
    grid.rows=std::max(1,(count+grid.columns-1)/grid.columns);
    QByteArray key=QByteArray::number(me);
    for(int i=0;i<count;++i){
        auto uuid=cams[i].toObject()["uuid"].toString();
        key+=":"+uuid.toUtf8();
        grid.tiles.append(mv::TileConfig{me?mv::TileKind::Source:mv::TileKind::Scene,uuid,"",uuid,i%grid.columns,i/grid.columns,1,1});
    }
    if(key!=layoutKey){
        arm->setChecked(false);
        layoutKey=key;
        canvas->apply(grid);
        for(int i=0;i<count;++i)canvas->linkedTiles()[i]->linkedClick=[this,me,i]{
            if(!arm->isChecked()||meBox->currentIndex()!=me+1)return;
            if(!linkview::controller(me,i,snapshot)["accepted"].toBool()){
                arm->setChecked(false);
                statusBar()->showMessage("전환 보류 · 상태 확인 후 클릭 전환을 다시 켜세요",2500);
            }
        };
    }
    auto &tiles=canvas->linkedTiles();
    mv::VideoTile::refreshVideos(tiles);
    QSet<QString> pgm,pvw;
    bool connected=linkview::tally(pgm,pvw);
    QStringList red,green,diff;
    for(int i=0;i<count;++i){
        auto cam=cams[i].toObject();
        auto name=cam["name"].toString(),alias=cam["alias"].toString();
        auto num=QString::number(i+1);
        int flags=tiles[i]->busFlags();
        if(flags&1)red<<num;
        if(flags&2)green<<num;
        bool mismatch=connected && flags!=((pgm.contains(name)?1:0)|(pvw.contains(name)?2:0));
        if(mismatch)diff<<num;
        tiles[i]->linkedName(QString(i==selected?"● ":"")+(cam["warning"].toBool()||mismatch?"⚠ ":"")+"CAM "+num+" · "+(alias.isEmpty()?name:alias));
    }
    auto list=[](const QStringList &l){return l.empty()?QStringLiteral("–"):l.join(",");};
    if(!statusBar()->currentMessage().startsWith("전환 보류"))
        statusBar()->showMessage(QString("%1 · %2   선택 %3   PGM %4   PVW %5   Tally %6").arg(meBox->currentText(),state["linked"].toBool()&&bank["group"].toInt()?"연동":"개별",QString::number(selected+1),list(red),list(green),!connected?"미연결":diff.empty()?QStringLiteral("일치"):"차이 "+list(diff)));
}
	void shutdown() { canvas->suspend(); close(); }
protected:
	void keyPressEvent(QKeyEvent *event) override
	{
		if (event->key() == Qt::Key_Escape && isFullScreen()) { leaveFullscreen(); event->accept(); }
		else QMainWindow::keyPressEvent(event);
	}
	void closeEvent(QCloseEvent *event) override
    {
        arm->setChecked(false);
        QMainWindow::closeEvent(event);
        if (!event->isAccepted()) return;
        canvas->suspend();
        // Qt may recreate native child windows on reopen. Never reuse a swap
        // chain attached to a previous HWND. showEvent rebuilds from config.
        initialized = false;
    }
	void showEvent(QShowEvent *event) override {
        QMainWindow::showEvent(event);
        if (initialized) canvas->resume();
        else QTimer::singleShot(0, this, [this] {
            // Create native surfaces after the parent window has been shown.
            if (!isVisible() || initialized) return;
            initialized = true;
            layoutKey.clear();
            if(meBox->currentIndex()>0){syncLink();if(meBox->currentIndex()>0)return;}
            canvas->apply(config);
        });
    }
private:
	void warn(const QString &message) { QMessageBox::warning(this, QStringLiteral("멀티뷰 설정"), message); }
	void apply(const mv::LayoutConfig &candidate)
	{
		if (!writeLayout(settingsPath(), candidate)) { warn(QStringLiteral("설정을 저장하지 못했습니다.")); return; }
		meBox->setCurrentIndex(0);
        config = candidate;
		canvas->apply(config);
	}
	void edit()
	{
		mv::SettingsDialog dialog(this, config);
		if (dialog.exec() == QDialog::Accepted) apply(dialog.resultConfig());
	}
	void refreshMonitors()
	{
		QString previous = monitors->currentData().toString();
		monitors->clear();
		for (auto *screen : QGuiApplication::screens()) {
			const auto size = screen->geometry().size();
			monitors->addItem(QStringLiteral("%1 · %2×%3").arg(screen->name()).arg(size.width()).arg(size.height()), screen->name());
		}
		int index = monitors->findData(previous);
		if (index >= 0) monitors->setCurrentIndex(index);
	}
	void enterFullscreen()
	{
		const auto screens = QGuiApplication::screens();
		int index = monitors->currentIndex();
		if (index < 0 || index >= screens.size()) return;
		normalGeometry = saveGeometry();
		showNormal();
		setGeometry(screens[index]->geometry());
		toolbar->hide();
		showFullScreen();
	}
	void leaveFullscreen()
	{
		showNormal();
		toolbar->show();
		if (!normalGeometry.isEmpty()) restoreGeometry(normalGeometry);
	}
	mv::LayoutConfig config;
	Canvas *canvas = nullptr;
	QToolBar *toolbar = nullptr;
	QComboBox *monitors = nullptr;
	QByteArray normalGeometry;
};

QPointer<MultiviewWindow> window;
QPointer<QAction> menuAction;
void frontendEvent(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_EXIT) {
		if (window) { window->shutdown(); delete window.data(); }
		if (menuAction) menuAction->setEnabled(false);
	}
}
} // namespace

bool obs_module_load(void)
{
	blog(LOG_INFO, "[multiview-plus] %s loaded (OBS %s / Windows x64)", mv::Identity, obs_get_version_string());
	return true;
}

void obs_module_post_load(void)
{
	auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
    auto *docks = main ? main->findChild<QMenu *>("menuDocks") : nullptr;
    if (docks)
        menuAction = docks->addAction(QStringLiteral("SJ-Multiview"));
    else
        menuAction = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction("SJ-Multiview"));
	if (!menuAction) return;
	QObject::connect(menuAction, &QAction::triggered, menuAction, [] {
		if (!window) window = new MultiviewWindow;
		window->show();
		window->raise();
		window->activateWindow();
	});
	obs_frontend_add_event_callback(frontendEvent, nullptr);
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(frontendEvent, nullptr);
	if (window) delete window.data();
	if (menuAction) delete menuAction.data();
}
