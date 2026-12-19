#pragma once
#include "version.hpp"
#include <QApplication>
#include <QBoxLayout>
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QTabWidget>
#include <QWindow>
namespace mv::ui {
// Keep the stylesheet local to our widgets. OBS and other docks own their palettes.
inline QString menus(){
    return QStringLiteral(R"(
QMenu {background:#232831;color:#eef2f8;border:1px solid #505867;padding:4px;}
QMenu::item {padding:6px 30px 6px 26px;border-radius:4px;}
QMenu::item:selected {background:#205bc8;color:white;}
QMenu::item:disabled {color:#8993a3;}
QMenu::separator {height:1px;background:#424b5d;margin:4px 6px;}
)");
}
inline void decorate(QDialog *w,QVBoxLayout *root,const QString &title){
    w->setStyleSheet(menus()+QStringLiteral(R"(
QDialog,QWidget[sjPage="true"] {background:#1d2028;color:#eef2f8;}
QLabel,QCheckBox,QRadioButton,QTabBar {color:#eef2f8;}
QLabel[sjHeading="true"] {font-size:16px;font-weight:700;}
QLabel[sjMuted="true"] {color:#b9c4d5;}
QLabel[sjSection="true"] {background:#303543;border:1px solid #485063;border-radius:4px;padding:6px 9px;font-weight:600;}
QLabel[sjState="true"] {color:#becce0;background:#232932;border-radius:4px;padding:5px 8px;}
QLineEdit,QComboBox,QSpinBox,QPushButton {background:#323744;color:#eef2f8;border:1px solid #505867;border-radius:5px;padding:5px 8px;min-height:18px;}
QComboBox,QSpinBox {padding-right:20px;}
QComboBox QAbstractItemView,QListWidget {background:#252b35;color:white;selection-background-color:#205bc8;selection-color:white;border:1px solid #505867;}
QPushButton:hover,QComboBox:hover {background:#424b5d;border-color:#a6b5cb;}
QLineEdit:focus,QComboBox:focus,QSpinBox:focus,QPushButton:focus {border-color:#78adff;}
QPushButton:pressed {background:#262d3c;}
QPushButton[sjRole="primary"],QPushButton:checked {background:#205bc8;color:white;border-color:#477fea;font-weight:600;}
QPushButton[sjRole="primary"]:hover {background:#296add;}
QPushButton[sjRole="stop"] {background:#452932;color:#ffcad0;border-color:#954254;}
QPushButton[sjRole="stop"]:hover {background:#a51c35;color:white;}
QPushButton[sjRole="primary"]:disabled,QPushButton[sjRole="stop"]:disabled,QPushButton:disabled,QLineEdit:disabled,QComboBox:disabled,QSpinBox:disabled,QCheckBox:disabled {background:#282d37;color:#929dae;border-color:#393f4b;}
QCheckBox {spacing:6px;padding:3px 1px;}
QCheckBox::indicator {width:16px;height:16px;}
QTabWidget::pane {border:1px solid #434b59;border-radius:4px;background:#1d2028;}
QTabBar::tab {background:#292e39;border-bottom:2px solid transparent;padding:7px 12px;margin-right:3px;}
QTabBar::tab:selected {background:#323e55;border-bottom-color:#5895ff;color:white;font-weight:600;}
QTabBar::tab:hover:!selected {background:#353e4f;}
QTableWidget {background:#222731;alternate-background-color:#272e39;gridline-color:#383f4d;selection-background-color:#234f93;color:#eef2f8;}
QHeaderView::section,QTableCornerButton::section {background:#303543;color:#eef2f8;border:0;border-right:1px solid #454d5d;padding:6px;font-weight:600;}
QScrollArea {border:none;background:#1d2028;}
QSplitter::handle {background:#444d5e;}
)"));
    root->setContentsMargins(14,12,14,12);root->setSpacing(9);
    auto *head=new QHBoxLayout;
    auto *caption=new QLabel(title);caption->setProperty("sjHeading",true);
    auto *identity=new QLabel(QString::fromUtf8(Identity));identity->setProperty("sjMuted",true);
    identity->setObjectName("creatorVersionLabel");
    head->addWidget(caption);head->addStretch();head->addWidget(identity);root->addLayout(head);
}
inline QLabel *section(const QString &s){
    auto *label=new QLabel(s);label->setProperty("sjSection",true);return label;
}
inline void role(QPushButton *b,const char *name){
    b->setProperty("sjRole",QString::fromLatin1(name));b->setAutoDefault(false);
}
inline void fit(QDialog *w,int width,int height){
    auto *screen=w->parentWidget()?w->parentWidget()->screen():QGuiApplication::primaryScreen();
    if(screen){auto sz=screen->availableGeometry().size();width=qMin(width,sz.width()-38);height=qMin(height,sz.height()-68);}
    w->resize(width,height);
}
}
