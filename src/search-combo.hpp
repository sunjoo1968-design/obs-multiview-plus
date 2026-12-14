#pragma once
#include <QComboBox>
#include <QFrame>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QScreen>
#include <QSortFilterProxyModel>
#include <QVBoxLayout>
#include <algorithm>

namespace mv {
// Filter an independent view so typing never changes the saved UUID.
class SearchCombo final : public QComboBox {
    QFrame *popup_ = new QFrame(this, Qt::Popup);
    QLineEdit *search_ = new QLineEdit(popup_);
    QListView *list_ = new QListView(popup_);
    QLabel *empty_ = new QLabel(QStringLiteral("검색 결과 없음"), popup_);
    QSortFilterProxyModel *filter_ = new QSortFilterProxyModel(popup_);

    void highlight(int row)
    {
        const auto index = filter_->index(row, 0);
        list_->setCurrentIndex(index);
        if (index.isValid()) list_->scrollTo(index);
        empty_->setVisible(!filter_->rowCount());
        list_->setVisible(filter_->rowCount() > 0);
    }
    void choose(const QModelIndex &index)
    {
        const auto original = filter_->mapToSource(index);
        if (!original.isValid()) return;
        const int row = original.row();
        hidePopup();
        setCurrentIndex(row);
        setFocus();
    }
    bool eventFilter(QObject *obj, QEvent *event) override
    {
        if (obj == popup_ && event->type() == QEvent::Hide)
            QComboBox::hidePopup();
        if ((obj == search_ || obj == list_) && event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            switch (key->key()) {
            case Qt::Key_Escape: hidePopup(); setFocus(); return true;
            case Qt::Key_Return:
            case Qt::Key_Enter: choose(list_->currentIndex()); return true;
            case Qt::Key_Up:
            case Qt::Key_Down:
                if (filter_->rowCount())
                    highlight(std::clamp(list_->currentIndex().row() + (key->key() == Qt::Key_Up ? -1 : 1),
                                         0, filter_->rowCount() - 1));
                return true;
            }
        }
        return QComboBox::eventFilter(obj, event);
    }
public:
    SearchCombo(QWidget *parent, const QString &hint) : QComboBox(parent)
    {
        popup_->setFrameShape(QFrame::StyledPanel);
        popup_->setAttribute(Qt::WA_NoMouseReplay);
        auto *layout = new QVBoxLayout(popup_);
        layout->setContentsMargins(6,6,6,6);
        layout->addWidget(search_);
        layout->addWidget(list_, 1);
        layout->addWidget(empty_, 1);
        empty_->setAlignment(Qt::AlignCenter);
        search_->setPlaceholderText(hint);
        search_->setClearButtonEnabled(true);
        filter_->setSourceModel(model());
        filter_->setFilterCaseSensitivity(Qt::CaseInsensitive);
        list_->setModel(filter_);
        list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        list_->setUniformItemSizes(true);
        search_->installEventFilter(this);
        list_->installEventFilter(this);
        popup_->installEventFilter(this);
        connect(search_, &QLineEdit::textChanged, this, [this](const QString &query) {
            filter_->setFilterFixedString(query.trimmed());
            highlight(query.trimmed().isEmpty() ? currentIndex() : 0);
        });
        connect(list_, &QListView::clicked, this, &SearchCombo::choose);
    }
    void showPopup() override
    {
        if (!isEnabled()) return;
        search_->clear();
        highlight(currentIndex());
        const QRect area = screen()->availableGeometry();
        const QPoint top = mapToGlobal(QPoint(0,0));
        const int below = area.bottom()+1-top.y()-height();
        const int above = top.y()-area.top();
        const int w = std::min(area.width(), std::max(width(), 310));
        const int h = std::min(std::max(above,below), search_->sizeHint().height()+24+
                               std::clamp(count(),3,12)*std::max(24,list_->sizeHintForRow(0)));
        popup_->setGeometry(std::clamp(top.x(),area.left(),area.right()+1-w),
                            below >= h ? top.y()+height() : top.y()-h, w, h);
        popup_->show();
        list_->scrollTo(list_->currentIndex());
        search_->setFocus(Qt::PopupFocusReason);
    }
    void hidePopup() override
    {
        popup_->hide();
        QComboBox::hidePopup();
    }
};
}
