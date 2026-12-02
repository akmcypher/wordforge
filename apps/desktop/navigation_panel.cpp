#include "apps/desktop/page_view.hpp"
#include "apps/desktop/shell.hpp"
#include <QAbstractListModel>
#include <QCache>
#include <QIcon>
#include <QListView>
#include <QSet>
#include <QTabWidget>
#include <QTreeWidget>
#include <algorithm>

namespace wf {
namespace {
const QSize thumbnailSize{104, 136};

class PageThumbnails : public QAbstractListModel {
  public:
    PageThumbnails(PageView *view, QObject *parent)
        : QAbstractListModel(parent), view_(view), count_(view->layout().pageCount) {
        connect(view, &PageView::layoutChanged, this, [this] {
            thumbnails_.clear();
            const int count = view_->layout().pageCount;
            if (count != count_) {
                beginResetModel();
                count_ = count;
                endResetModel();
            } else if (count > 0) {
                emit dataChanged(index(0), index(count - 1), {Qt::DecorationRole});
            }
        });
    }

    int rowCount(const QModelIndex &parent) const override {
        return parent.isValid() ? 0 : count_;
    }

    QVariant data(const QModelIndex &index, int role) const override {
        if (!index.isValid() || index.row() >= count_)
            return {};
        const int page = index.row();
        if (role == Qt::DisplayRole || role == Qt::AccessibleTextRole)
            return QString("Page %1").arg(page + 1);
        if (role != Qt::DecorationRole)
            return {};
        if (const auto *cached = thumbnails_.object(page))
            return *cached;
        const QIcon icon(QPixmap::fromImage(view_->pageThumbnail(page, thumbnailSize)));
        thumbnails_.insert(page, new QIcon(icon));
        return icon;
    }

  private:
    PageView *view_;
    int count_;
    mutable QCache<int, QIcon> thumbnails_{64};
};

void refreshHeadings(PageView *view, QTreeWidget *tree) {
    QSet<qulonglong> collapsed;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        const auto *item = tree->topLevelItem(i);
        if (item->childCount() && !item->isExpanded())
            collapsed.insert(item->data(0, Qt::UserRole).toULongLong());
    }
    const auto selected =
        tree->currentItem() ? tree->currentItem()->data(0, Qt::UserRole).toULongLong() : 0;
    tree->clear();
    QTreeWidgetItem *chapter = nullptr;
    for (const auto &paragraph : view->document().paragraphs) {
        const bool subheading = paragraph.style == "Heading2";
        if (!subheading && paragraph.style != "Heading1" && paragraph.style != "Title")
            continue;
        if (paragraph.cell)
            continue;
        QString text;
        for (const auto &run : paragraph.runs)
            if (!run.atom() && !run.deleted)
                text += QString::fromStdU16String(run.text());
        text = text.simplified();
        if (text.isEmpty())
            continue;
        auto *item =
            subheading && chapter ? new QTreeWidgetItem(chapter) : new QTreeWidgetItem(tree);
        item->setText(0, text);
        item->setToolTip(0, text);
        item->setData(0, Qt::UserRole, QVariant::fromValue<qulonglong>(paragraph.id));
        if (!subheading)
            chapter = paragraph.style == "Heading1" ? item : nullptr;
        if (paragraph.id == selected)
            tree->setCurrentItem(item);
    }
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto *item = tree->topLevelItem(i);
        item->setExpanded(!collapsed.contains(item->data(0, Qt::UserRole).toULongLong()));
    }
}
} // namespace

NavigationPanel::NavigationPanel(PageView *view, QWidget *parent)
    : QDockWidget("Navigation pane", parent) {
    setObjectName("navigationPanel");
    setFeatures(QDockWidget::DockWidgetClosable);
    auto *tabs = new QTabWidget;
    tabs->setObjectName("navigationTabs");
    auto *headings = new QTreeWidget;
    headings->setObjectName("navigationHeadings");
    headings->setAccessibleName("Document headings");
    headings->setHeaderHidden(true);
    headings->setUniformRowHeights(true);
    tabs->addTab(headings, "Headings");
    auto *pages = new QListView;
    pages->setObjectName("navigationPages");
    pages->setAccessibleName("Document pages");
    pages->setIconSize(thumbnailSize);
    pages->setViewMode(QListView::IconMode);
    pages->setMovement(QListView::Static);
    pages->setFlow(QListView::TopToBottom);
    pages->setWrapping(false);
    pages->setUniformItemSizes(true);
    pages->setGridSize(QSize(146, 164));
    pages->setLayoutMode(QListView::Batched);
    pages->setModel(new PageThumbnails(view, pages));
    tabs->addTab(pages, "Pages");
    setWidget(tabs);

    const auto updateHeadings = [view, headings] {
        if (headings->isVisible())
            refreshHeadings(view, headings);
    };
    connect(view, &PageView::contentChanged, this, updateHeadings);
    connect(this, &QDockWidget::visibilityChanged, this, updateHeadings);
    connect(tabs, &QTabWidget::currentChanged, this, updateHeadings);

    const auto goToHeading = [view](QTreeWidgetItem *item) {
        const auto id = item->data(0, Qt::UserRole).toULongLong();
        const auto &paragraphs = view->document().paragraphs;
        const auto heading = std::find_if(paragraphs.begin(), paragraphs.end(),
                                          [id](const auto &p) { return p.id == id; });
        if (heading != paragraphs.end()) {
            const Position start{static_cast<std::size_t>(heading - paragraphs.begin()), 0};
            view->selectRange({start, start});
        }
    };
    connect(headings, &QTreeWidget::itemClicked, this, goToHeading);
    connect(headings, &QTreeWidget::itemActivated, this, goToHeading);
    const auto goToPage = [view](const QModelIndex &index) { view->goToPage(index.row() + 1); };
    connect(pages, &QListView::clicked, this, goToPage);
    connect(pages, &QListView::activated, this, goToPage);
}
} // namespace wf
