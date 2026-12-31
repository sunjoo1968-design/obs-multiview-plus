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
#include <QToolButton>
#include <QElapsedTimer>
#include <QSettings>
#include <QBoxLayout>
#include <QWindow>
#include <QCursor>
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#include <QTimer>
#include "controller-link.hpp"
#include <QLabel>
#include <QStatusBar>

OBS_DECLARE_MODULE()
#include "outputs.hpp"
MODULE_EXPORT const char *obs_module_version(void) { return MV_VERSION; }
MODULE_EXPORT const char *obs_module_author(void) { return "SunjooAn"; }
MODULE_EXPORT uint32_t sunjoo_obs_link_contract(void) { return 2; }
MODULE_EXPORT const char *obs_module_description(void) {
    return "Custom native multiview with flexible layouts and visibility tally";
}
MODULE_EXPORT const char *obs_module_name(void) { return mv::WindowTitle; }

namespace {
QString settingsPath() {
    char *path = obs_module_config_path("layout.json");
    QString result = QString::fromUtf8(path ? path : "");
    bfree(path);
    return result;
}

bool writeLayout(const QString &path, const mv::LayoutConfig &config) {
    if (path.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath()))
        return false;
    QSaveFile file(path);
    const QByteArray bytes = QJsonDocument(mv::toJson(config)).toJson();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool readLayout(const QString &path, mv::LayoutConfig &config, QString *error) {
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
    explicit Canvas(QWidget *parent) : QWidget(parent) {
        setStyleSheet(QStringLiteral("background: #080a0c;"));
        setMinimumSize(180, 100);
        refreshTimer.setInterval(200);
        connect(&refreshTimer, &QTimer::timeout, this, [this] { mv::VideoTile::refreshVideos(tiles); });
    }
    void apply(const mv::LayoutConfig &config) {
        for (auto *tile : tiles)
            delete tile;
        tiles.clear();
        layout = config;
        for (const auto &entry : layout.tiles) {
            auto *tile = new mv::VideoTile(entry, layout.showNames, this);
            tile->setPerformance(layout.performance, layout.auxiliaryFps);
            tile->setClickOptions(layout.clickSwitch, layout.doubleClickTransition);
            tiles.push_back(tile);
            tile->show();
        }
        arrange();
    }
    const auto &linkedTiles() const { return tiles; }
    void suspend() {
        for (auto *tile : tiles)
            tile->suspend();
    }
    void resume() {
        for (auto *tile : tiles)
            tile->resume();
    }

  protected:
    void showEvent(QShowEvent *event) override {
        QWidget::showEvent(event);
        refreshTimer.start();
    }
    void hideEvent(QHideEvent *event) override {
        refreshTimer.stop();
        QWidget::hideEvent(event);
    }
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        arrange();
    }

  private:
    void arrange() {
        const double aspect = layout.portrait ? 9.0 / 16.0 : 16.0 / 9.0;
        int cw = width();
        int ch = qRound(cw / aspect);
        if (ch > height()) {
            ch = height();
            cw = qRound(ch * aspect);
        }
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

QString windowPrefsPath() {
    return QFileInfo(settingsPath()).dir().filePath("window.ini");
}
QString monitorId(QScreen *screen) {
    if (!screen || screen->serialNumber().trimmed().isEmpty()) return {};
    return screen->manufacturer() + "/" + screen->model() + "/" + screen->serialNumber();
}

class MultiviewWindow final : public QMainWindow {
  public:
    MultiviewWindow() : QMainWindow(nullptr) {
        setWindowTitle(QString::fromUtf8(mv::WindowTitle));
        setStyleSheet(mv::ui::menus());
        auto *identity = new QLabel(QString::fromUtf8(mv::Identity), this);
        identity->setObjectName("creatorVersionLabel");
        identity->setTextFormat(Qt::PlainText);
        identity->setStyleSheet("font-size: 11px;");
        statusBar()->setSizeGripEnabled(false);
        statusBar()->addPermanentWidget(identity);

        config = mv::defaultLayout();
        QString error;
        if (QFile::exists(settingsPath()) && !readLayout(settingsPath(), config, &error))
            blog(LOG_WARNING, "[multiview-plus] Config load failed: %s", error.toUtf8().constData());
        canvas = new Canvas(this);
        setCentralWidget(canvas);
        menuPanel = new QWidget(this);
        menuPanel->setObjectName("sjMenu");
        setMenuWidget(menuPanel);
        menuPanel->setStyleSheet(R"(
            QWidget#sjMenu{background:#1d2028;}
            #sjMenu QToolButton,#sjMenu QComboBox{background:#323744;color:#e9edf6;border:1px solid #505867;
                border-radius:4px; padding:3px 4px; min-width:0px;}
            #sjMenu QToolButton:hover,#sjMenu QComboBox:hover{background:#414a5d;}
            #sjMenu QToolButton:checked{background:#205bc8;border:1px solid #477fea;color:white;}
            #sjMenu QToolButton#sjOutputs{background:#205bc8;border:1px solid #477fea;color:white;font-weight:600;}
            #sjMenu QToolButton#sjOutputs:hover{background:#296add;}
            #sjMenu QToolButton:disabled{color:#949baa;}
        )");
        rows = new QBoxLayout(QBoxLayout::TopToBottom, menuPanel);
        rows->setContentsMargins(4, 4, 4, 4);
        rows->setSpacing(4);
        auto *first = new QHBoxLayout, *second = new QHBoxLayout;
        for (auto *line : {first, second}) {
            line->setSpacing(4);
            rows->addLayout(line);
        }
        auto combo = [this](QHBoxLayout *line, const char *name) {
            auto *box = new QComboBox(menuPanel);
            box->setObjectName(name);
            box->setMinimumContentsLength(1);
            box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            line->addWidget(box, 5);
            return box;
        };
        auto button = [this](QHBoxLayout *line, const char *name, QString label, int stretch) {
            auto *b = new QToolButton(menuPanel);
            b->setObjectName(name);
            b->setDefaultAction(new QAction(label, b));
            b->setToolTip(label);
            b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            line->addWidget(b, stretch);
            return b;
        };
        meBox = combo(first, "sjMe");
        meBox->addItem("기존 레이아웃");
        clickButton = button(first, "sjClick", "클릭 전환", 3);
        arm = clickButton->defaultAction();
        arm->setCheckable(true);
        arm->setEnabled(false);
        connect(meBox, &QComboBox::currentIndexChanged, this, [this] {
            arm->setChecked(false);
            syncLink();
        });
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] { syncLink(); });
        timer->start(400);
        setupButton = button(first, "sjSetup", "레이아웃 설정", 4);
        auto *settings = setupButton->defaultAction();
        presetButton = button(second, "sjPresets", "프리셋", 3);
        auto *presetMenu = new QMenu(presetButton);
        presetButton->setStyleSheet("QToolButton::menu-indicator{image:none;width:0px;}");
        presetButton->setMenu(presetMenu);
        presetButton->setPopupMode(QToolButton::InstantPopup);
        connect(settings, &QAction::triggered, this, [this] { edit(); });
        auto *save = presetMenu->addAction(QStringLiteral("프리셋 내보내기"));
        connect(save, &QAction::triggered, this, [this] {
            auto path = QFileDialog::getSaveFileName(this, QStringLiteral("레이아웃 저장"), "multiview.json",
                                                     "JSON (*.json)");
            if (!path.isEmpty() && !writeLayout(path, config))
                warn(QStringLiteral("설정 파일을 저장하지 못했습니다."));
        });
        auto *load = presetMenu->addAction(QStringLiteral("프리셋 가져오기"));
        connect(load, &QAction::triggered, this, [this] {
            auto path = QFileDialog::getOpenFileName(this, QStringLiteral("레이아웃 열기"), {}, "JSON (*.json)");
            if (path.isEmpty())
                return;
            auto candidate = config;
            QString error;
            if (!readLayout(path, candidate, &error)) {
                warn(error);
                return;
            }
            apply(candidate);
        });
        monitors = combo(second, "sjMonitor");
        heightButton = button(second, "sjFit", "높이 맞춤", 4);
        fit = heightButton->defaultAction();
        fit->setCheckable(true);
        heightButton->setToolTip("화면 높이 맞춤 · 작업 표시줄을 제외한 모니터 상하단에 맞춤");
        fullButton = button(second, "sjFullscreen", "전체 화면", 4);
        connect(fullButton->defaultAction(), &QAction::triggered, this, [this] { enterFullscreen(); });
        fold = new QToolButton(this);
        fold->setObjectName("sjFold");
        statusBar()->insertPermanentWidget(0, fold);
        auto *options = new QToolButton(this);
        options->setText("보기");
        options->setObjectName("sjView");
        auto *view = new QMenu(options);
        options->setMenu(view);
        options->setPopupMode(QToolButton::InstantPopup);
        options->setStyleSheet("QToolButton::menu-indicator{image:none;width:0px;}");
        statusBar()->insertPermanentWidget(1, options);
        summary = new QLabel(this);
        summary->setStyleSheet("color:#54dce7;font-size:11px;");
        summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        statusBar()->addWidget(summary, 1);
        view->addAction(fit);
        outputs=new mv::Outputs(this,config);
        outButton=button(first,"sjOutputs","출력 관리",3);
        connect(outButton->defaultAction(),&QAction::triggered,this,[this]{outputs->show();outputs->raise();});
        view->addAction("출력 관리 · PD / NDI / WebRTC", this, [this]{outputs->show();outputs->raise();});
        fit->setText("화면 높이 맞춤");
        aspectLock = view->addAction("화면 비율 고정");
        pinned = view->addAction("항상 위에 표시");
        automatic = view->addAction("메뉴 자동 숨김");
        manual = view->addAction("메뉴 숨기기");
        restoreAction = view->addAction("OBS 시작 시 마지막 창 상태 복원");
        restoreAction->setObjectName("sjRestoreWindow");
        restoreAction->setCheckable(true);
        for (auto *a : {aspectLock, pinned, automatic, manual})
            a->setCheckable(true);
        manual->setShortcut(QKeySequence("Ctrl+M"));
        addAction(manual);
        QSettings prefs(prefPath(), QSettings::IniFormat);
        restoreAction->setChecked(prefs.value("restoreWindow", true).toBool());
        connect(restoreAction, &QAction::toggled, this, [this](bool on) {
            QSettings prefs(prefPath(), QSettings::IniFormat);
            prefs.setValue("restoreWindow", on);
            if (!on) prefs.setValue("windowOpen", false);
        });
        fit->setChecked(prefs.value("fitHeight", true).toBool());
        aspectLock->setChecked(prefs.value("aspect", true).toBool());
        pinned->setChecked(prefs.value("top", false).toBool());
        automatic->setChecked(prefs.value("autoHide", false).toBool());
        manual->setChecked(prefs.value("hidden", false).toBool());
        savedSize = prefs.value("canvas").toSize();
        anchor = prefs.value("offset", QPoint(-1, 0)).toPoint();
        savedMonitor = prefs.value("screen").toString();
        savedId = prefs.value("screenId").toString();
        if (!savedId.isEmpty()) {
            for (auto *s : QGuiApplication::screens())
                if (monitorId(s) == savedId) { savedMonitor = s->name(); break; }
        }
        if (prefs.value("portrait", config.portrait).toBool() != config.portrait)
            savedSize = {};
        refreshMonitors();
        updateInfo(config);
        arrangeMenu(config.portrait ? 440 : 1100);
        updateMenu();
        connect(fold, &QToolButton::clicked, this, [this] {
            if (isFullScreen()) {
                leaveFullscreen();
                manual->setChecked(false);
                reveal();
                return;
            }
            if (menuPanel->isHidden()) {
                manual->setChecked(false);
                reveal();
            } else
                manual->setChecked(true);
        });
        connect(manual, &QAction::toggled, this, [this] {
            if (!manual->isChecked() && isFullScreen())
                leaveFullscreen();
            reveal();
            savePrefs();
        });
        connect(automatic, &QAction::toggled, this, [this](bool on) {
            if (on)
                manual->setChecked(false);
            reveal();
            savePrefs();
        });
        connect(pinned, &QAction::toggled, this, [this] {
            pin();
            savePrefs();
        });
        connect(aspectLock, &QAction::toggled, this, [this] {
            place();
            savePrefs();
        });
        connect(fit, &QAction::toggled, this, [this] {
            if (isFullScreen())
                leaveFullscreen();
            if (isMaximized())
                showNormal();
            place();
            savePrefs();
        });
        connect(monitors, &QComboBox::activated, this, [this](int i) {
            const auto screens = QGuiApplication::screens();
            if (i < 0 || i >= screens.size())
                return;
            anchor = QPoint(-1, 0);
            disconnected.clear();
            pendingMode.clear();
            savedMonitor = screens[i]->name();
            if (isFullScreen())
                leaveFullscreen();
            if (isMaximized())
                showNormal();
            place(screens[i]);
            schedulePlacement();
            savePrefs();
        });
        const int preferred = monitors->findData(savedMonitor);
        if (!savedMonitor.isEmpty() && !matches(QGuiApplication::screens().value(preferred), savedMonitor)) {
            disconnected=savedMonitor; restoreAnchor=anchor; restoreSize=savedSize;
        }
        connect(qApp, &QGuiApplication::screenAdded, this, [this](QScreen *) {
            refreshMonitors();
            QTimer::singleShot(300,this,[this]{
                if(disconnected.isEmpty())return;
                for(auto *s:QGuiApplication::screens())if(matches(s, disconnected)){
                    savedMonitor=s->name(); disconnected.clear(); anchor=restoreAnchor;
                    savedSize=restoreSize; userResize=false; settle.stop();
                    if(normal()) { place(s); applyMode(); }
                    else if(!isVisible()) initialized=false;
                    savePrefs();break;
                }
            });
        });
        connect(qApp, &QGuiApplication::screenRemoved, this, [this](QScreen *removed) {
            refreshMonitors();
            if (!disconnected.isEmpty() || !matches(removed, savedMonitor)) return;
            pendingMode = currentMode();
            disconnected = savedMonitor;
            restoreAnchor = anchor;
            restoreSize = savedSize;
            settle.stop();
            if (isFullScreen()) leaveFullscreen();
            if (isMaximized()) showNormal();
            QTimer::singleShot(0, this, [this] {
                if (!disconnected.isEmpty()) place(QGuiApplication::primaryScreen());
            });
        });
        settle.setSingleShot(true);
        connect(&settle, &QTimer::timeout, this, [this] { rememberWindow(); });
        auto *hover = new QTimer(this);
        connect(hover, &QTimer::timeout, this, [this] {
            if (!isVisible() || isMinimized() || manual->isChecked() || isFullScreen() || !automatic->isChecked())
                return;
            const QPoint pt = mapFromGlobal(QCursor::pos());
            if (QApplication::activePopupWidget() || QApplication::activeModalWidget() ||
                (rect().contains(pt) && pt.y() < (menuPanel->isHidden() ? 8 : menuPanel->height() + 4))) {
                reveal();
                return;
            }
            if (!autoHidden && idle.elapsed() >= 2500) {
                autoHidden = true;
                updateMenu();
            }
        });
        hover->start(125);
        setContextMenuPolicy(Qt::CustomContextMenu);
        connect(this, &QWidget::customContextMenuRequested, this, [this, settings](QPoint pos) {
            QMenu menu(this);
            menu.addAction(settings);
            menu.addAction("출력 관리",this,[this]{outputs->show();outputs->raise();});
            menu.addAction(fit);
            menu.addAction(aspectLock);
            menu.addAction(pinned);
            menu.addAction(automatic);
            menu.addAction(manual);
            menu.addAction(restoreAction);
            menu.addAction("창 모드 (Esc)", this, [this] { leaveFullscreen(); });
            menu.addAction("닫기", this, [this] { close(); });
            menu.exec(mapToGlobal(pos));
        });
    }
    bool initialized = false;
    QComboBox *meBox = nullptr;
    QAction *arm = nullptr;
    QByteArray snapshot, layoutKey, route;
    void syncLink() {
        if (!initialized || !isVisible())
            return;
        auto state = linkview::controller();
        auto banks = state["banks"].toArray();
        int me = meBox->currentIndex() - 1;
        {
            QSignalBlocker block(meBox);
            while (meBox->count() > banks.size() + 1)
                meBox->removeItem(meBox->count() - 1);
            for (int n = 0; n < banks.size(); ++n) {
                auto obj = banks[n].toObject();
                int g = obj["group"].toInt();
                QString name = obj["label"].toString() + " · " + (g ? QString(QChar('A' + g - 1)) : "독립");
                if (meBox->count() <= n + 1)
                    meBox->addItem(name);
                else if (meBox->itemText(n + 1) != name)
                    meBox->setItemText(n + 1, name);
            }
            if (!pendingBank.isEmpty() && !banks.isEmpty()) {
                const int index = meBox->findText(pendingBank);
                pendingBank.clear();
                if (index > 0) {
                    meBox->setCurrentIndex(index);
                    me = index - 1;
                }
            }
            if (me >= banks.size()) {
                meBox->setCurrentIndex(0);
                me = -1;
                arm->setChecked(false);
            }
        }
        arm->setEnabled(me >= 0);
        if (me < 0) {
            if (!layoutKey.isEmpty()) {
                canvas->apply(config);
                updateInfo(config);
                layoutKey.clear();
                statusBar()->clearMessage();
            }
            return;
        }
        auto bank = banks[me].toObject();
        auto cams = bank["cameras"].toArray();
        auto selected = bank["selected"].toInt();
        QByteArray nextRoute = state["linked"].toBool() ? "group" : "single";
        for (auto row : banks)
            nextRoute += ":" + QByteArray::number(row.toObject()["group"].toInt());
        if (route != nextRoute) {
            route = nextRoute;
            arm->setChecked(false);
        }
        snapshot = QJsonDocument(state).toJson(QJsonDocument::Compact);
        mv::LayoutConfig grid;
        grid.portrait = config.portrait;
        grid.performance = config.performance;
        grid.auxiliaryFps = config.auxiliaryFps;
        int count = int(cams.size());
        grid.columns = std::max(1, int(std::ceil(std::sqrt(count))));
        grid.rows = std::max(1, (count + grid.columns - 1) / grid.columns);
        QByteArray key = QByteArray::number(me);
        for (int i = 0; i < count; ++i) {
            auto uuid = cams[i].toObject()["uuid"].toString();
            key += ":" + uuid.toUtf8();
            grid.tiles.append(mv::TileConfig{me ? mv::TileKind::Source : mv::TileKind::Scene, uuid, "", uuid,
                                             i % grid.columns, i / grid.columns, 1, 1});
        }
        if (key != layoutKey) {
            arm->setChecked(false);
            layoutKey = key;
            canvas->apply(grid);
            updateInfo(grid);
            for (int i = 0; i < count; ++i)
                canvas->linkedTiles()[i]->linkedClick = [this, me, i] {
                    if (!arm->isChecked() || meBox->currentIndex() != me + 1)
                        return;
                    if (!linkview::controller(me, i, snapshot)["accepted"].toBool()) {
                        arm->setChecked(false);
                        statusBar()->showMessage("전환 보류 · 상태 확인 후 클릭 전환을 다시 켜세요", 2500);
                    }
                };
        }
        auto &tiles = canvas->linkedTiles();
        mv::VideoTile::refreshVideos(tiles);
        QSet<QString> pgm, pvw;
        bool connected = linkview::tally(pgm, pvw);
        QStringList red, green, diff;
        for (int i = 0; i < count; ++i) {
            auto cam = cams[i].toObject();
            auto name = cam["name"].toString(), alias = cam["alias"].toString();
            auto num = QString::number(i + 1);
            int flags = tiles[i]->busFlags();
            if (flags & 1)
                red << num;
            if (flags & 2)
                green << num;
            bool mismatch = connected && flags != ((pgm.contains(name) ? 1 : 0) | (pvw.contains(name) ? 2 : 0));
            if (mismatch)
                diff << num;
            tiles[i]->linkedName(QString(i == selected ? "● " : "") +
                                 (cam["warning"].toBool() || mismatch ? "⚠ " : "") + "CAM " + num + " · " +
                                 (alias.isEmpty() ? name : alias));
        }
        auto list = [](const QStringList &l) { return l.empty() ? QStringLiteral("–") : l.join(","); };
        if (!statusBar()->currentMessage().startsWith("전환 보류")) {
            auto details =
                QString("%1 · %2   선택 %3   PGM %4   PVW %5   Tally %6")
                    .arg(meBox->currentText(), state["linked"].toBool() && bank["group"].toInt() ? "연동" : "개별",
                         QString::number(selected + 1), list(red), list(green),
                         !connected     ? "미연결"
                         : diff.empty() ? QStringLiteral("일치")
                                        : "차이 " + list(diff));
            summary->setToolTip(details);
            summary->setText(width() > 780 ? details
                                           : QString("●%1  PGM %2  PVW %3  %4")
                                                 .arg(QString::number(selected + 1), list(red), list(green),
                                                      !connected     ? "Tally –"
                                                      : diff.empty() ? QStringLiteral("Tally ✓")
                                                                     : "⚠ " + list(diff)));
        }
    }
    void reopen(const QString &mode) {
        pendingMode = mode;
        pendingBank = QSettings(prefPath(), QSettings::IniFormat).value("windowBank").toString();
        show();
    }
    void saveSession() {
        if (ending) return;
        ending = true;
        if (settle.isActive() && normal()) rememberWindow();
        if (isVisible()) savePrefs();
        QSettings prefs(prefPath(), QSettings::IniFormat);
        prefs.setValue("windowOpen", restoreAction->isChecked() && isVisible());
        if (isVisible()) {
            prefs.setValue("windowMode", pendingMode.isEmpty() ? currentMode() : pendingMode);
            prefs.setValue("windowBank", meBox->currentIndex() > 0 ? meBox->currentText() : pendingBank);
        }
    }
    void shutdown() {
        saveSession();
        canvas->suspend();
        close();
    }

  protected:
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape && isFullScreen()) {
            leaveFullscreen();
            event->accept();
        } else
            QMainWindow::keyPressEvent(event);
    }
    void closeEvent(QCloseEvent *event) override {
        arm->setChecked(false);
        if (settle.isActive())
            rememberWindow();
        savePrefs();
        settle.stop();
        QMainWindow::closeEvent(event);
        if (!event->isAccepted())
            return;
        if (!ending) {
            pendingMode.clear();
            pendingBank.clear();
            QSettings(prefPath(), QSettings::IniFormat).setValue("windowOpen", false);
        }
        outputs->onHidden();
        canvas->suspend();
        // Qt may recreate native child windows on reopen. Never reuse a swap
        // chain attached to a previous HWND. showEvent rebuilds from config.
        initialized = false;
    }
    void showEvent(QShowEvent *event) override {
        QMainWindow::showEvent(event);
        if (initialized)
            canvas->resume();
        else
            QTimer::singleShot(0, this, [this] {
                // Create native surfaces after the parent window has been shown.
                if (!isVisible() || initialized)
                    return;
                initialized = true;
                if (!listening) {
                    listening = true;
                    connect(windowHandle(), &QWindow::screenChanged, this, [this](QScreen *s) {
                        if (!s || !normal())
                            return;
                        if (!placing) {
                            savedMonitor = s->name();
                            settle.start(150);
                        } else
                            schedulePlacement();
                        refreshMonitors();
                    });
                }
                reveal();
                pin();
                auto screens = QGuiApplication::screens();
                auto idx = monitors->findData(savedMonitor);
                place(disconnected.isEmpty() && idx >= 0 ? screens.value(idx) : QGuiApplication::primaryScreen());
                applyMode();
                schedulePlacement();
                layoutKey.clear();
                if (!pendingBank.isEmpty() || meBox->currentIndex() > 0) {
                    syncLink();
                    if (meBox->currentIndex() > 0)
                        return;
                }
                canvas->apply(config);
            });
    }

  private:
    void warn(const QString &message) { QMessageBox::warning(this, QStringLiteral("멀티뷰 설정"), message); }
    void apply(const mv::LayoutConfig &candidate) {
        if (!writeLayout(settingsPath(), candidate)) {
            warn(QStringLiteral("설정을 저장하지 못했습니다."));
            return;
        }
        meBox->setCurrentIndex(0);
        if (candidate.portrait != config.portrait)
            savedSize = {};
        config = candidate;
        canvas->apply(config);
        updateInfo(config);
        place();
        savePrefs();
    }
    void edit() {
        mv::SettingsDialog dialog(this, config);
        if (dialog.exec() == QDialog::Accepted)
            apply(dialog.resultConfig());
    }
    void rememberWindow() {
        if (!normal() || placing || !screen())
            return;
        auto *display = screen();
        savedMonitor = display->name();
        if (disconnected.isEmpty()) savedId = monitorId(display);
        monitors->setCurrentIndex(monitors->findData(savedMonitor));
        auto margins = visibleFrame();
        anchor =
            geometry().topLeft() - QPoint(margins.left(), margins.top()) - display->availableGeometry().topLeft();
        if (!fit->isChecked() && userResize)
            savedSize = canvas->size();
        place(display);
        userResize = false;
        savePrefs();
    }
    QString prefPath() const { return windowPrefsPath(); }
    void savePrefs() {
        QSettings prefs(prefPath(), QSettings::IniFormat);
        prefs.setValue("screen", disconnected.isEmpty()?savedMonitor:disconnected);
        prefs.setValue("screenId", savedId);
        prefs.setValue("offset", disconnected.isEmpty()?anchor:restoreAnchor);
        prefs.setValue("canvas", disconnected.isEmpty()?savedSize:restoreSize);
        prefs.setValue("portrait", config.portrait);
        prefs.setValue("aspect", aspectLock->isChecked());
        prefs.setValue("top", pinned->isChecked());
        prefs.setValue("fitHeight", fit->isChecked());
        prefs.setValue("autoHide", automatic->isChecked());
        prefs.setValue("hidden", manual->isChecked());
    }
    double ratio() const { return config.portrait ? 9.0 / 16 : 16.0 / 9; }
    bool normal() const {
        return initialized && isVisible() && !isFullScreen() && !isMaximized() && !isMinimized();
    }
    void pin() {
        if (!isVisible())
            return;
        windowHandle()->setFlag(Qt::WindowStaysOnTopHint, pinned->isChecked());
        SetWindowPos(reinterpret_cast<HWND>(winId()), pinned->isChecked() ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0,
                     0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    void updateInfo(const mv::LayoutConfig &c) {
        summary->setToolTip({});
        summary->setText(QString("%1 · %2 × %3").arg(c.portrait ? "9:16" : "16:9").arg(c.columns).arg(c.rows));
    }
    void arrangeMenu(int w) {
        bool narrow = config.portrait || w < 970;
        rows->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        if (!narrow) {
            rows->setStretch(0, 15);
            rows->setStretch(1, 16);
        } else {
            rows->setStretch(0, 1);
            rows->setStretch(1, 1);
        }
        bool compactLabels = w < 440;
        outButton->setText(compactLabels?"출력":"출력 관리");
        outButton->setVisible(w>=295);
        setupButton->setText(compactLabels ? "설정" : "레이아웃 설정");
        clickButton->setText(compactLabels ? "전환" : "클릭 전환");
        heightButton->setText(w < 300 ? "높이" : "높이 맞춤");
        fullButton->setText(compactLabels ? "전체" : "전체 화면");
        presetButton->setText(w < 280 ? "파일" : w < 380 ? "프리셋" : "프리셋 ▾");
        for (int i = 0; i < monitors->count(); i++)
            monitors->setItemText(i, QString(compactLabels ? "화면 %1" : "모니터 %1").arg(i + 1));
        if (w < 300 && meBox->itemText(0) != "기본")
            meBox->setItemText(0, "기본");
        if (w >= 300 && meBox->itemText(0) == "기본")
            meBox->setItemText(0, "기존 레이아웃");
        const int line = std::max(29, fontMetrics().height() + 12);
        for (auto *b : {clickButton, setupButton, outButton, presetButton, heightButton, fullButton})
            b->setFixedHeight(line);
        meBox->setFixedHeight(line);
        monitors->setFixedHeight(line);
        menuPanel->setFixedHeight(narrow ? line * 2 + 12 : line + 8);
    }
    void reveal() {
        autoHidden = false;
        idle.restart();
        updateMenu();
    }
    void updateMenu() {
        bool hide = manual->isChecked() || autoHidden || isFullScreen();
        fold->setText(hide ? "▴ 메뉴" : "▾ 접기");
        fold->setToolTip("메뉴 숨기기 / 펼치기 (Ctrl+M)");
        manual->setText(manual->isChecked() ? "메뉴 펼치기" : "메뉴 숨기기");
        if (menuPanel->isHidden() != hide) {
            menuPanel->setVisible(!hide);
            if (initialized)
                schedulePlacement();
        }
    }
    void refreshMonitors() {
        QSignalBlocker block(monitors);
        monitors->clear();
        for (auto *s : QGuiApplication::screens()) {
            int i = monitors->count();
            monitors->addItem(QString("모니터 %1").arg(i + 1), s->name());
            const auto pixels = s->size() * s->devicePixelRatio();
            monitors->setItemData(i,
                                  QString("%1 · %2×%3 · %4%")
                                      .arg(s->name())
                                      .arg(pixels.width())
                                      .arg(pixels.height())
                                      .arg(qRound(100 * s->devicePixelRatio())),
                                  Qt::ToolTipRole);
            if (!watched.contains(s)) {
                watched.insert(s);
                connect(s, &QScreen::availableGeometryChanged, this, [this] { schedulePlacement(); });
                connect(s, &QScreen::logicalDotsPerInchChanged, this, [this] { refreshMonitors(); schedulePlacement(); });
                connect(s, &QObject::destroyed, this, [this, s] { watched.remove(s); });
            }
        }
        int i = monitors->findData(savedMonitor);
        if (i >= 0)
            monitors->setCurrentIndex(i);
    }
    void schedulePlacement() {
        if (pending)
            return;
        pending = true;
        QTimer::singleShot(0, this, [this] {
            pending = false;
            place();
        });
    }
    QMargins visibleFrame() const {
        auto hwnd = reinterpret_cast<HWND>(winId());
        POINT origin{};
        RECT bounds{}, client{};
        if (ClientToScreen(hwnd, &origin) && GetClientRect(hwnd, &client) &&
            SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof bounds))) {
            const double scale = devicePixelRatioF();
            return QMargins(qRound((origin.x - bounds.left) / scale), qRound((origin.y - bounds.top) / scale),
                            qRound((bounds.right - origin.x - client.right) / scale),
                            qRound((bounds.bottom - origin.y - client.bottom) / scale));
        }
        return windowHandle()->frameMargins();
    }
    void place(QScreen *display = nullptr) {
        if (!normal() || placing)
            return;
        if (!display)
            display = screen();
        if (!display)
            return;
        placing = true;
        settle.stop();
        // Qt geometry uses logical pixels. Subtract the visible frame, not the invisible DWM resize border.
        const QRect work = display->availableGeometry();
        auto frame = visibleFrame();
        const int maxW = work.width() - frame.left() - frame.right();
        const int maxH = work.height() - frame.top() - frame.bottom();
        int chrome = 0;
        QSize video;
        for (int pass = 0; pass < 3; pass++) {
            chrome = statusBar()->sizeHint().height() + (menuPanel->isHidden() ? 0 : menuPanel->height());
            int room = std::max(1, maxH - chrome);
            bool fill = fit->isChecked() || !savedSize.isValid();
            int vh = fill ? room : std::clamp(savedSize.height(), 1, room);
            const QSize fitted=mv::fitCanvas(maxW,vh,config.portrait);
            int vw=fitted.width();
            vh=fitted.height();
            if (!aspectLock->isChecked() && savedSize.isValid() && !fit->isChecked()) {
                vw = std::min(savedSize.width(), maxW);
                vh = std::min(savedSize.height(), room);
            }
            video = QSize(vw, vh);
            arrangeMenu(vw);
        }
        int width = video.width() + frame.left() + frame.right();
        int height = video.height() + chrome + frame.top() + frame.bottom();
        int x = anchor.x() == -1 ? work.width() - width : anchor.x();
        int y = fit->isChecked() ? 0 : anchor.y();
        x = std::clamp(x, 0, std::max(0, work.width() - width));
        y = std::clamp(y, 0, std::max(0, work.height() - height));
        setGeometry(work.x() + x + frame.left(), work.y() + y + frame.top(), video.width(),
                    video.height() + chrome);
        if (!savedSize.isValid() || (!fit->isChecked() && userResize))
            savedSize = video;
        savedMonitor = display->name();
        if (disconnected.isEmpty()) savedId = monitorId(display);
        monitors->setCurrentIndex(monitors->findData(savedMonitor));
        if (pinned->isChecked())
            pin();
        placing = false;
    }
    void changeEvent(QEvent *event) override {
        QMainWindow::changeEvent(event);
        if (event->type() != QEvent::WindowStateChange || !initialized || ending) return;
        // The native resize while leaving fullscreen/maximized is not a user drag.
        settle.stop();
        userResize = false;
        if (!normal()) return;
        returning = true;
        QTimer::singleShot(0, this, [this] {
            returning = false;
            if (!normal() || ending) return;
            updateMenu();
            place();
        });
    }
    void resizeEvent(QResizeEvent *e) override {
        QMainWindow::resizeEvent(e);
        if (!normal() || placing || returning)
            return;
        userResize = true;
        settle.start(130);
    }
    void moveEvent(QMoveEvent *e) override {
        QMainWindow::moveEvent(e);
        if (normal() && !placing && !returning)
            settle.start(130);
    }
    bool nativeEvent(const QByteArray &kind, void *message, qintptr *result) override {
        MSG *msg = static_cast<MSG *>(message);
        if (msg->message == WM_SIZING && normal() && aspectLock->isChecked() && !fit->isChecked()) {
            auto *r = reinterpret_cast<RECT *>(msg->lParam);
            const auto edge = msg->wParam;
            const double scale = devicePixelRatioF();
            RECT old{};
            GetWindowRect(msg->hwnd, &old);
            int dx = old.right - old.left - qRound(canvas->width() * scale);
            int dy = old.bottom - old.top - qRound(canvas->height() * scale);
            if (edge == WMSZ_TOP || edge == WMSZ_BOTTOM)
                r->right = r->left + dx + qRound((r->bottom - r->top - dy) * ratio());
            else {
                int h = dy + qRound((r->right - r->left - dx) / ratio());
                if (edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT)
                    r->top = r->bottom - h;
                else
                    r->bottom = r->top + h;
            }
            *result = TRUE;
            return true;
        }
        return QMainWindow::nativeEvent(kind, message, result);
    }
    void enterFullscreen() {
        if (isFullScreen())
            return;
        settle.stop();
        normalGeometry = saveGeometry();
        showFullScreen();
        updateMenu();
    }
    void leaveFullscreen() {
        if (!isFullScreen())
            return;
        placing = true;
        showNormal();
        if (!normalGeometry.isEmpty())
            restoreGeometry(normalGeometry);
        placing = false;
        reveal();
        schedulePlacement();
    }
    bool matches(QScreen *s, const QString &name) const {
        return s && (savedId.isEmpty() ? s->name() == name : monitorId(s) == savedId);
    }
    QString currentMode() const {
        if (isMinimized()) return "normal";
        return isFullScreen() ? "full" : isMaximized() ? "max" : "normal";
    }
    void applyMode() {
        if (!disconnected.isEmpty() || pendingMode.isEmpty()) return;
        const QString mode = pendingMode;
        pendingMode.clear();
        if (mode == "full") enterFullscreen();
        else if (mode == "max") showMaximized();
    }
    QAction *restoreAction = nullptr;
    bool ending = false, returning = false;
    QString pendingMode, pendingBank, savedId;
    QSet<QScreen *> watched;
    QTimer settle;
    QElapsedTimer idle;
    QPoint anchor;
    QSize savedSize;
    QString savedMonitor, disconnected;
    QPoint restoreAnchor;
    QSize restoreSize;
    QWidget *menuPanel = nullptr;
    QBoxLayout *rows = nullptr;
    QToolButton *clickButton, *setupButton, *heightButton, *fullButton, *presetButton, *fold;
    QAction *fit, *aspectLock, *pinned, *automatic, *manual;
    QLabel *summary;
    bool placing = false, pending = false, userResize = false, autoHidden = false;
    bool listening = false;
    mv::LayoutConfig config;
    mv::Outputs *outputs=nullptr;
    QToolButton *outButton=nullptr;
    Canvas *canvas = nullptr;

    QComboBox *monitors = nullptr;
    QByteArray normalGeometry;
};

QPointer<MultiviewWindow> window;
QPointer<QAction> menuAction;
void frontendEvent(enum obs_frontend_event event, void *) {
    if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING && !window) {
        QSettings prefs(windowPrefsPath(), QSettings::IniFormat);
        const bool open = prefs.value("restoreWindow", true).toBool() && prefs.value("windowOpen", false).toBool();
        if (open || mv::Outputs::hasRestore()) window = new MultiviewWindow;
        if (open) window->reopen(prefs.value("windowMode", "normal").toString());
    }
    if (event == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN && window) window->saveSession();
    if (event == OBS_FRONTEND_EVENT_EXIT) {
        if (window) {
            window->shutdown();
            delete window.data();
        }
        if (menuAction)
            menuAction->setEnabled(false);
    }
}
} // namespace

bool obs_module_load(void) {
    blog(LOG_INFO, "[multiview-plus] %s loaded (OBS %s / Windows x64)", mv::Identity, obs_get_version_string());
    return true;
}

void obs_module_post_load(void) {
    auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
    auto *docks = main ? main->findChild<QMenu *>("menuDocks") : nullptr;
    if (docks)
        menuAction = docks->addAction(QStringLiteral("SJ-Multiview"));
    else
        menuAction = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction("SJ-Multiview"));
    if (!menuAction)
        return;
    QObject::connect(menuAction, &QAction::triggered, menuAction, [] {
        if (!window)
            window = new MultiviewWindow;
        window->show();
        window->raise();
        window->activateWindow();
    });
    obs_frontend_add_event_callback(frontendEvent, nullptr);
}

void obs_module_unload(void) {
    obs_frontend_remove_event_callback(frontendEvent, nullptr);
    if (window)
        delete window.data();
    if (menuAction)
        delete menuAction.data();
}
