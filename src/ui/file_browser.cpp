#include "ui/file_browser.h"

#include <QAction>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListView>
#include <QMenu>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QStandardPaths>
#include <QToolButton>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStyle>
#include <QMenu>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#include "ui/resolume_theme.h"
#include "ui/theme.h"

namespace rona::ui {
namespace {

bool isSupportedFile(const QString& path) {
    static const QSet<QString> suffixes = {
        QStringLiteral("mov"),  QStringLiteral("mp4"),  QStringLiteral("m4v"),
        QStringLiteral("mkv"),  QStringLiteral("webm"), QStringLiteral("avi"),
        QStringLiteral("mxf"),  QStringLiteral("mp3"),  QStringLiteral("wav"),
        QStringLiteral("ogg"),  QStringLiteral("aac"),  QStringLiteral("flac"),
        QStringLiteral("m4a"),  QStringLiteral("opus"), QStringLiteral("png"),
        QStringLiteral("jpg"),  QStringLiteral("jpeg"), QStringLiteral("gif"),
        QStringLiteral("webp"), QStringLiteral("bmp"),  QStringLiteral("html"),
        QStringLiteral("htm"),  QStringLiteral("mid"),  QStringLiteral("midi")};
    const int dot = path.lastIndexOf(QLatin1Char('.'));
    if (dot < 0 || dot + 1 >= path.size()) return false;
    return suffixes.contains(path.mid(dot + 1).toLower());
}

QString cleanedDirectory(const QString& path) {
    QString text = QDir::fromNativeSeparators(path.trimmed());
    static const QRegularExpression driveOnly(QStringLiteral("^[A-Za-z]:$"));
    if (driveOnly.match(text).hasMatch()) text += QLatin1Char('/');
    if (text.isEmpty()) return {};
    const QFileInfo info(text);
    if (!info.exists() || !info.isDir()) return {};
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

/// Same normalization as cleanedDirectory but keeps paths that are currently
/// unavailable (e.g. an unplugged drive) so favorites survive.
QString normalizedPath(const QString& path) {
    QString text = QDir::fromNativeSeparators(path.trimmed());
    static const QRegularExpression driveOnly(QStringLiteral("^[A-Za-z]:$"));
    if (driveOnly.match(text).hasMatch()) text += QLatin1Char('/');
    if (text.isEmpty()) return {};
    return QDir::cleanPath(text);
}

bool samePath(const QString& a, const QString& b) {
    if (a.isEmpty() || b.isEmpty()) return false;
    return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0;
}

QString favoriteLabel(const QString& path) {
    const QString name = QFileInfo(path).fileName();
    return name.isEmpty() ? QDir::toNativeSeparators(path) : name;
}

QIcon magnifierIcon() {
    QPixmap pixmap(14, 14);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(QColor("#8E8E93"), 1.4));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(QRectF(2.2, 2.2, 7.6, 7.6));
    painter.drawLine(QPointF(8.4, 8.4), QPointF(12.0, 12.0));
    painter.end();
    return QIcon(pixmap);
}

QIcon folderGlyph() {
    auto make = [](const QColor& stroke, const QColor& fill) {
        QPixmap pixmap(16, 16);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(stroke, 1.1));
        painter.setBrush(fill);
        QPainterPath path;
        path.moveTo(2.0, 4.5);
        path.lineTo(6.2, 4.5);
        path.lineTo(7.6, 6.0);
        path.lineTo(14.0, 6.0);
        path.lineTo(14.0, 12.5);
        path.lineTo(2.0, 12.5);
        path.closeSubpath();
        painter.drawPath(path);
        painter.end();
        return QIcon(pixmap);
    };
    static const QIcon darkIcon = make(QColor("#C8C8C8"), QColor("#8E8E8E"));
    static const QIcon brightIcon = make(QColor("#0A0A0A"), QColor("#0A0A0A"));
    return qGray(token("bg.panel").rgb()) > 140 ? brightIcon : darkIcon;
}

QIcon fileGlyph() {
    auto make = [](const QColor& stroke) {
        QPixmap pixmap(16, 16);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(stroke, 1.15));
        painter.setBrush(Qt::NoBrush);
        QPainterPath page;
        page.moveTo(3.5, 2.0);
        page.lineTo(10.0, 2.0);
        page.lineTo(12.5, 4.5);
        page.lineTo(12.5, 14.0);
        page.lineTo(3.5, 14.0);
        page.closeSubpath();
        painter.drawPath(page);
        painter.drawLine(QPointF(10.0, 2.0), QPointF(10.0, 4.5));
        painter.drawLine(QPointF(10.0, 4.5), QPointF(12.5, 4.5));
        painter.end();
        return QIcon(pixmap);
    };
    static const QIcon darkIcon = make(QColor("#B8B8B8"));
    static const QIcon brightIcon = make(QColor("#0A0A0A"));
    return qGray(token("bg.panel").rgb()) > 140 ? brightIcon : darkIcon;
}

QIcon heartIcon(bool filled) {
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath path;
    path.moveTo(8.0, 13.4);
    path.cubicTo(1.2, 8.8, 1.2, 4.6, 4.3, 3.3);
    path.cubicTo(6.2, 2.5, 7.6, 3.7, 8.0, 4.7);
    path.cubicTo(8.4, 3.7, 9.8, 2.5, 11.7, 3.3);
    path.cubicTo(14.8, 4.6, 14.8, 8.8, 8.0, 13.4);
    path.closeSubpath();
    if (filled) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#80FFD2"));
    } else {
        painter.setPen(QPen(QColor("#B8B8B8"), 1.1));
        painter.setBrush(Qt::NoBrush);
    }
    painter.drawPath(path);
    painter.end();
    return QIcon(pixmap);
}

QString startDirectory() {
    static const QStandardPaths::StandardLocation locations[] = {
        QStandardPaths::MoviesLocation,
        QStandardPaths::PicturesLocation,
        QStandardPaths::MusicLocation,
        QStandardPaths::HomeLocation,
    };
    for (const auto location : locations) {
        const QString path = QStandardPaths::writableLocation(location);
        if (!path.isEmpty() && QDir(path).exists()) return QDir::cleanPath(path);
    }
    return QDir::homePath();
}

} // namespace

/// Filters the filesystem model to folders plus supported media/images. Search
/// only narrows files; folders stay visible so navigation keeps working.
class FileFilterProxy : public QSortFilterProxyModel {
public:
    explicit FileFilterProxy(QObject* parent = nullptr)
        : QSortFilterProxyModel(parent) {}

    void setMediaOnly(bool enabled) {
        if (mediaOnly_ == enabled) return;
        mediaOnly_ = enabled;
        invalidateFilter();
    }
    void setSearch(const QString& text) {
        const QString trimmed = text.trimmed();
        if (search_ == trimmed) return;
        search_ = trimmed;
        invalidateFilter();
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if ((role == Qt::DisplayRole || role == Qt::DecorationRole) && index.isValid()) {
            auto* fs = qobject_cast<QFileSystemModel*>(sourceModel());
            if (fs) {
                const QModelIndex source = mapToSource(index);
                if (fs->isDir(source)) {
                    if (role == Qt::DisplayRole)
                        return QStringLiteral("\u25b8  ") + fs->fileName(source);
                    return folderGlyph();
                }
                if (role == Qt::DecorationRole) return fileGlyph();
            }
        }
        return QSortFilterProxyModel::data(index, role);
    }

    Qt::ItemFlags flags(const QModelIndex& index) const override {
        Qt::ItemFlags base = QSortFilterProxyModel::flags(index);
        if (!index.isValid()) return base;
        if (auto* fs = qobject_cast<QFileSystemModel*>(sourceModel())) {
            const QModelIndex source = mapToSource(index);
            if (fs->isDir(source)) return base & ~Qt::ItemIsDragEnabled;
            return base | Qt::ItemIsDragEnabled;
        }
        return base;
    }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override {
        auto* fs = qobject_cast<QFileSystemModel*>(sourceModel());
        if (!fs) return true;
        const QModelIndex index = fs->index(sourceRow, 0, sourceParent);
        if (!index.isValid()) return false;
        if (fs->isDir(index)) return true;
        const QString name = fs->fileName(index);
        if (!search_.isEmpty() && !name.contains(search_, Qt::CaseInsensitive))
            return false;
        if (!mediaOnly_) return true;
        return isSupportedFile(name);
    }

    bool lessThan(const QModelIndex& left, const QModelIndex& right) const override {
        auto* fs = qobject_cast<QFileSystemModel*>(sourceModel());
        if (fs) {
            const bool leftDir = fs->isDir(left);
            const bool rightDir = fs->isDir(right);
            if (leftDir != rightDir) return leftDir;
        }
        return QSortFilterProxyModel::lessThan(left, right);
    }

private:
    bool mediaOnly_ = true;
    QString search_;
};

FileBrowser::FileBrowser(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // --- favorites ---------------------------------------------------------
    auto* side = new QWidget(this);
    side->setFixedWidth(156);
    auto* sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(0, 0, 0, 0);
    sideLayout->setSpacing(4);

    auto* favoritesHeader = new QHBoxLayout();
    auto* favoritesLabel = new QLabel(QStringLiteral("Favorites"), side);
    favoritesLabel->setStyleSheet(
        QStringLiteral("color:#8E8E93;font-size:10px;font-weight:600;"));
    favoriteButton_ = new QToolButton(side);
    favoriteButton_->setText(QStringLiteral("\u2605"));
    favoriteButton_->setCheckable(true);
    favoriteButton_->setFixedSize(22, 22);
    favoriteButton_->setToolTip(QStringLiteral("Add or remove the current folder"));
    favoriteButton_->setStyleSheet(QStringLiteral(
        "QToolButton{border:1px solid #232326;border-radius:3px;background:#101012;"
        "color:#6E6E73;font-size:12px;}"
        "QToolButton:hover{color:#80FFD2;}"
        "QToolButton:checked{color:#80FFD2;background:#132320;border-color:#80FFD2;}"));
    favoritesHeader->addWidget(favoritesLabel, 1);
    favoritesHeader->addWidget(favoriteButton_);
    sideLayout->addLayout(favoritesHeader);

    favorites_ = new QListWidget(side);
    favorites_->setStyleSheet(QStringLiteral(
        "QListWidget{background:#0D0D0E;border:1px solid #232326;border-radius:4px;"
        "color:#D8D8DC;font-size:10px;outline:none;}"
        "QListWidget::item{height:22px;padding:0 4px;}"
        "QListWidget::item:selected{background:#17302B;color:#8EF6EC;}"));
    favorites_->setContextMenuPolicy(Qt::CustomContextMenu);
    favorites_->setUniformItemSizes(true);
    sideLayout->addWidget(favorites_, 1);
    // The favourites list is no longer a sidebar (Resolume keeps it behind the heart and
    // the path dropdown); it stays alive so the existing favourite helpers keep working.
    side->hide();

    // --- navigation and files ---------------------------------------------
    auto* main = new QVBoxLayout();
    main->setContentsMargins(6, 4, 6, 6);
    main->setSpacing(4);

    auto* navigation = new QHBoxLayout();
    navigation->setSpacing(3);
    const QString buttonStyle = QStringLiteral(
        "QToolButton{border:1px solid %1;background:%2;color:#D8D8D8;font-size:12px;"
        "padding:0;}")
                                   .arg(QLatin1String(resolume::kBorder))
                                   .arg(QLatin1String(resolume::kPanel));
    const QString buttonHover = QStringLiteral(
        "QToolButton:hover{background:#222222;color:#FFFFFF;}");
    auto* back = new QToolButton(this);
    back->hide();
    auto* home = new QToolButton(this);
    home->hide();
    auto* up = new QToolButton(this);
    up->setText(QStringLiteral("\u2191"));
    up->setToolTip(QStringLiteral("Parent folder"));
    up->setFixedSize(26, 24);
    up->setStyleSheet(buttonStyle + buttonHover);

    pathEdit_ = new QLineEdit(this);
    pathEdit_->setPlaceholderText(QStringLiteral("Folder path"));
    pathEdit_->setFixedHeight(24);
    pathEdit_->setStyleSheet(QStringLiteral(
        "QLineEdit{border:1px solid %1;background:%2;color:#D8D8D8;font-size:11px;"
        "padding:0 6px;}")
                                 .arg(QLatin1String(resolume::kBorder))
                                 .arg(QLatin1String(resolume::kPanel)));
    auto* historyButton = new QToolButton(this);
    historyButton->setText(QStringLiteral("\u25be"));
    historyButton->setToolTip(QStringLiteral("Favourites and recent folders"));
    historyButton->setFixedSize(22, 24);
    historyButton->setStyleSheet(buttonStyle + buttonHover);

    favoriteButton_ = new QToolButton(this);
    favoriteButton_->setCheckable(true);
    favoriteButton_->setFixedSize(26, 24);
    favoriteButton_->setIconSize(QSize(14, 14));
    favoriteButton_->setIcon(heartIcon(false));
    favoriteButton_->setToolTip(QStringLiteral("Add or remove the current folder"));
    favoriteButton_->setStyleSheet(QStringLiteral(
        "QToolButton{border:none;background:transparent;color:#8E8E93;padding:0;}"
        "QToolButton:hover{background:#1E1E1E;}"
        "QToolButton:checked{background:transparent;}"));

    auto* viewButton = new QToolButton(this);
    viewButton->setFixedSize(26, 24);
    viewButton->setToolTip(QStringLiteral("List / grid"));
    viewButton->setStyleSheet(QStringLiteral(
        "QToolButton{border:none;background:transparent;color:#D8D8D8;padding:0;}"
        "QToolButton:hover{background:#1E1E1E;}"));

    navigation->addWidget(up);
    navigation->addWidget(pathEdit_, 1);
    navigation->addWidget(historyButton);
    navigation->addWidget(favoriteButton_);
    navigation->addWidget(viewButton);
    main->addLayout(navigation);

    searchEdit_ = new QLineEdit(this);
    searchEdit_->setPlaceholderText(QStringLiteral("Search"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setFixedHeight(24);
    searchEdit_->addAction(magnifierIcon(), QLineEdit::LeadingPosition);
    searchEdit_->setStyleSheet(QStringLiteral(
        "QLineEdit{border:1px solid %1;background:%2;color:#D8D8D8;font-size:11px;"
        "padding:0 6px;}")
                                   .arg(QLatin1String(resolume::kBorder))
                                   .arg(QLatin1String(resolume::kPanel)));
    mediaOnly_ = new QCheckBox(QStringLiteral("Media only"), this);
    mediaOnly_->setChecked(true);
    mediaOnly_->hide();
    main->addWidget(searchEdit_);

    view_ = new QListView(this);
    view_->setViewMode(QListView::ListMode);
    view_->setFlow(QListView::TopToBottom);
    view_->setWrapping(false);
    view_->setResizeMode(QListView::Adjust);
    view_->setMovement(QListView::Static);
    view_->setUniformItemSizes(true);
    view_->setIconSize(QSize(16, 16));
    view_->setSpacing(0);
    view_->setWordWrap(false);
    view_->setTextElideMode(Qt::ElideMiddle);
    view_->setSelectionMode(QAbstractItemView::SingleSelection);
    view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view_->setDragEnabled(true);
    view_->setDragDropMode(QAbstractItemView::DragOnly);
    view_->setDefaultDropAction(Qt::CopyAction);
    view_->setAcceptDrops(false);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    view_->setStyleSheet(QStringLiteral(
        "QListView{background:#0B0B0B;border:none;color:#D8D8D8;font-size:11px;"
        "outline:none;}"
        "QListView::item{height:26px;padding:0 4px;border:none;}"
        "QListView::item:hover{background:#1A1A1A;}"
        "QListView::item:selected{background:#233B33;color:#E8FFF8;}"));
    main->addWidget(view_, 1);
    root->addLayout(main, 1);

    auto applyViewMode = [this, viewButton] {
        view_->setViewMode(gridView_ ? QListView::IconMode : QListView::ListMode);
        view_->setFlow(gridView_ ? QListView::LeftToRight : QListView::TopToBottom);
        view_->setWrapping(gridView_);
        view_->setIconSize(gridView_ ? QSize(48, 48) : QSize(16, 16));
        view_->setGridSize(gridView_ ? QSize(104, 82) : QSize(0, 26));
        view_->setWordWrap(gridView_);
        // Note: QListView::setViewMode() resets movement/dragEnabled in Qt6! Re-assert DragOnly
        // here so click-and-drag from Files onto ClipCell or Clip Panel always works.
        view_->setDragEnabled(true);
        view_->setDragDropMode(QAbstractItemView::DragOnly);
        view_->setDefaultDropAction(Qt::CopyAction);
        view_->setAcceptDrops(false);
        viewButton->setIcon(style()->standardIcon(
            gridView_ ? QStyle::SP_FileDialogListView : QStyle::SP_FileDialogDetailedView));
    };
    applyViewMode();
    refreshTheme();
    connect(viewButton, &QToolButton::clicked, this, [this, applyViewMode] {
        gridView_ = !gridView_;
        applyViewMode();
    });
    connect(historyButton, &QToolButton::clicked, this, [this, historyButton] {
        QMenu menu(this);
        for (const QString& path : favoritePaths_) {
            QAction* action = menu.addAction(QStringLiteral("\u2665  %1").arg(favoriteLabel(path)));
            connect(action, &QAction::triggered, this, [this, path] { navigateTo(path); });
        }
        if (!favoritePaths_.isEmpty() && !history_.isEmpty()) menu.addSeparator();
        for (int i = history_.size() - 1, shown = 0; i >= 0 && shown < 10; --i, ++shown) {
            const QString path = history_[i];
            QAction* action = menu.addAction(QStringLiteral("\u21b3  %1").arg(
                QDir::toNativeSeparators(path)));
            connect(action, &QAction::triggered, this, [this, path] { navigateTo(path); });
        }
        menu.addSeparator();
        QAction* homeAction = menu.addAction(QStringLiteral("Media folder"));
        connect(homeAction, &QAction::triggered, this, [this] { navigateTo(startDirectory()); });
        menu.exec(historyButton->mapToGlobal(QPoint(0, historyButton->height())));
    });

    model_ = new QFileSystemModel(this);
    model_->setReadOnly(true);
    model_->setFilter(QDir::AllDirs | QDir::Files | QDir::NoDotAndDotDot);
    model_->setNameFilterDisables(false);
    proxy_ = new FileFilterProxy(this);
    proxy_->setSourceModel(model_);
    proxy_->setDynamicSortFilter(true);
    proxy_->setSortCaseSensitivity(Qt::CaseInsensitive);
    proxy_->sort(0, Qt::AscendingOrder);
    view_->setModel(proxy_);

    connect(back, &QToolButton::clicked, this, [this] {
        if (history_.isEmpty()) return;
        const QString previous = history_.takeLast();
        navigateTo(previous, false);
    });
    connect(up, &QToolButton::clicked, this, [this] {
        QDir directory(currentPath_);
        if (directory.cdUp()) navigateTo(directory.absolutePath());
    });
    connect(home, &QToolButton::clicked, this,
            [this] { navigateTo(startDirectory()); });
    connect(pathEdit_, &QLineEdit::editingFinished, this, [this] {
        if (!navigateTo(pathEdit_->text())) {
            const QSignalBlocker block(pathEdit_);
            pathEdit_->setText(QDir::toNativeSeparators(currentPath_));
        }
    });
    connect(searchEdit_, &QLineEdit::textChanged, this,
            [this](const QString& text) { proxy_->setSearch(text); });
    connect(mediaOnly_, &QCheckBox::toggled, this,
            [this](bool on) { proxy_->setMediaOnly(on); });
    connect(view_, &QListView::activated, this,
            [this](const QModelIndex& index) { activateIndex(index); });
    connect(view_, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& pos) { showViewMenu(pos); });
    connect(favorites_, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem* item) {
                if (item) navigateTo(item->data(Qt::UserRole).toString());
            });
    connect(favorites_, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& pos) { showFavoritesMenu(pos); });
    connect(favoriteButton_, &QToolButton::clicked, this,
            [this] { toggleFavorite(); });

    loadFavorites();
    refreshFavorites();

    QSettings settings;
    const QString last = cleanedDirectory(settings.value(QStringLiteral("files/lastPath")).toString());
    navigateTo(last.isEmpty() ? startDirectory() : last, false);
}

void FileBrowser::setOnFileActivated(std::function<void(const QString&)> callback) {
    onFileActivated_ = std::move(callback);
}

void FileBrowser::refreshTheme() {
    const bool bright = qGray(token("bg.panel").rgb()) > 140;
    const QString panelBg = QLatin1String(resolume::kPanel);
    const QString listBg = bright ? QStringLiteral("#FFF24D") : QStringLiteral("#0B0B0B");
    const QString borderHex = QLatin1String(resolume::kBorder);
    const QString textHex = token("text.primary").name();
    const QString dimHex = token("text.dim").name();
    const QString hoverBg = bright ? QStringLiteral("#FFD000") : QStringLiteral("#1E1E1E");
    const QString selBg = token("accent").name();
    const QString selFg = token("text.onAccent").name();

    if (pathEdit_) {
        pathEdit_->setStyleSheet(
            QStringLiteral("QLineEdit{border:1px solid %1;background:%2;color:%3;font-size:11px;padding:0 6px;}")
                .arg(borderHex, panelBg, textHex));
    }
    if (searchEdit_) {
        searchEdit_->setStyleSheet(
            QStringLiteral("QLineEdit{border:1px solid %1;background:%2;color:%3;font-size:11px;padding:0 6px;}")
                .arg(borderHex, panelBg, textHex));
    }
    if (view_) {
        view_->setStyleSheet(
            QStringLiteral("QListView{background-color:%1;border:1px solid %2;color:%3;font-size:11px;outline:none;}"
                           "QListView::item{height:26px;padding:0 4px;border:none;color:%3;}"
                           "QListView::item:hover{background-color:%4;color:%3;}"
                           "QListView::item:selected{background-color:%5;color:%6;}")
                .arg(listBg, borderHex, textHex, hoverBg, selBg, selFg));
        if (view_->viewport()) {
            view_->viewport()->setAutoFillBackground(true);
            QPalette vp = view_->viewport()->palette();
            vp.setColor(QPalette::Base, QColor(listBg));
            vp.setColor(QPalette::Window, QColor(listBg));
            vp.setColor(QPalette::Text, QColor(textHex));
            view_->viewport()->setPalette(vp);
            view_->viewport()->setStyleSheet(
                QStringLiteral("background-color:%1;color:%2;").arg(listBg, textHex));
            view_->viewport()->update();
        }
    }
    for (QToolButton* btn : findChildren<QToolButton*>()) {
        if (!btn) continue;
        if (btn == favoriteButton_) {
            btn->setStyleSheet(
                QStringLiteral("QToolButton{border:none;background:transparent;color:%1;padding:0;}"
                               "QToolButton:hover{background:%2;}")
                    .arg(dimHex, hoverBg));
        } else if (btn->text().isEmpty()) {
            btn->setStyleSheet(
                QStringLiteral("QToolButton{border:none;background:transparent;color:%1;padding:0;}"
                               "QToolButton:hover{background:%2;}")
                    .arg(textHex, hoverBg));
        } else {
            btn->setStyleSheet(
                QStringLiteral("QToolButton{border:1px solid %1;background:%2;color:%3;font-size:12px;padding:0;}"
                               "QToolButton:hover{background:%4;color:%3;}")
                    .arg(borderHex, panelBg, textHex, hoverBg));
        }
    }
}

bool FileBrowser::navigateTo(const QString& path, bool pushHistory) {
    const QString directory = cleanedDirectory(path);
    if (directory.isEmpty()) return false;
    if (!currentPath_.isEmpty() && directory != currentPath_ && pushHistory)
        history_.append(currentPath_);

    currentPath_ = directory;
    const QModelIndex root = model_->setRootPath(directory);
    view_->setRootIndex(proxy_->mapFromSource(root));
    {
        const QSignalBlocker block(pathEdit_);
        pathEdit_->setText(QDir::toNativeSeparators(directory));
    }
    updateFavoriteButton();

    QSettings settings;
    settings.setValue(QStringLiteral("files/lastPath"), directory);
    return true;
}

void FileBrowser::activateIndex(const QModelIndex& proxyIndex) {
    if (!proxyIndex.isValid()) return;
    const QModelIndex source = proxy_->mapToSource(proxyIndex);
    if (!source.isValid()) return;
    if (model_->isDir(source)) {
        navigateTo(model_->filePath(source));
        return;
    }
    const QString path = model_->filePath(source);
    if (onFileActivated_ && isSupportedFile(path)) onFileActivated_(path);
}

void FileBrowser::loadFavorites() {
    QSettings settings;
    if (settings.contains(QStringLiteral("files/favorites"))) {
        favoritePaths_ = settings.value(QStringLiteral("files/favorites")).toStringList();
    } else {
        const QStandardPaths::StandardLocation locations[] = {
            QStandardPaths::MoviesLocation,
            QStandardPaths::PicturesLocation,
            QStandardPaths::MusicLocation,
        };
        for (const auto location : locations) {
            const QString path = QStandardPaths::writableLocation(location);
            if (!path.isEmpty() && QDir(path).exists() &&
                !favoritePaths_.contains(QDir::cleanPath(path)))
                favoritePaths_.append(QDir::cleanPath(path));
        }
        settings.setValue(QStringLiteral("files/favorites"), favoritePaths_);
    }

    // Drop duplicates while keeping the user's order. Missing folders stay in the
    // list (a favorite on an unplugged drive should not disappear).
    QStringList cleaned;
    for (const QString& path : favoritePaths_) {
        const QString directory = normalizedPath(path);
        if (directory.isEmpty()) continue;
        if (std::any_of(cleaned.begin(), cleaned.end(),
                        [&](const QString& other) { return samePath(other, directory); }))
            continue;
        cleaned.append(directory);
    }
    favoritePaths_ = cleaned;
}

void FileBrowser::saveFavorites() {
    QSettings settings;
    settings.setValue(QStringLiteral("files/favorites"), favoritePaths_);
}

void FileBrowser::refreshFavorites() {
    if (!favorites_) return;
    QFileIconProvider provider;
    const QIcon folder = provider.icon(QFileIconProvider::Folder);
    favorites_->clear();
    for (const QString& path : favoritePaths_) {
        auto* item = new QListWidgetItem(folder, favoriteLabel(path), favorites_);
        item->setData(Qt::UserRole, path);
        item->setToolTip(QDir::toNativeSeparators(path));
    }
    updateFavoriteButton();
}

bool FileBrowser::isFavorite(const QString& path) const {
    if (path.isEmpty()) return false;
    return std::any_of(favoritePaths_.begin(), favoritePaths_.end(),
                       [&](const QString& favorite) { return samePath(favorite, path); });
}

void FileBrowser::updateFavoriteButton() {
    if (!favoriteButton_) return;
    const bool favorite = isFavorite(currentPath_);
    const QSignalBlocker block(favoriteButton_);
    favoriteButton_->setChecked(favorite);
    favoriteButton_->setIcon(heartIcon(favorite));
    favoriteButton_->setToolTip(favorite
                                    ? QStringLiteral("Remove current folder from favorites")
                                    : QStringLiteral("Add current folder to favorites"));
}

void FileBrowser::toggleFavorite() {
    if (currentPath_.isEmpty()) return;
    if (isFavorite(currentPath_)) {
        favoritePaths_.erase(std::remove_if(favoritePaths_.begin(), favoritePaths_.end(),
                                        [&](const QString& path) {
                                            return samePath(path, currentPath_);
                                        }),
                         favoritePaths_.end());
    } else {
        favoritePaths_.append(currentPath_);
    }
    saveFavorites();
    refreshFavorites();
}

void FileBrowser::removeFavorite(const QString& path) {
    favoritePaths_.erase(std::remove_if(favoritePaths_.begin(), favoritePaths_.end(),
                                    [&](const QString& favorite) {
                                        return samePath(favorite, path);
                                    }),
                     favoritePaths_.end());
    saveFavorites();
    refreshFavorites();
}

void FileBrowser::showViewMenu(const QPoint& pos) {
    const QModelIndex proxyIndex = view_->indexAt(pos);
    if (!proxyIndex.isValid()) return;
    const QModelIndex source = proxy_->mapToSource(proxyIndex);
    const QString path = model_->filePath(source);
    const bool directory = model_->isDir(source);

    QMenu menu(this);
    if (!directory && isSupportedFile(path) && onFileActivated_) {
        QAction* add = menu.addAction(QStringLiteral("Add to clip"));
        connect(add, &QAction::triggered, this, [this, path] {
            if (onFileActivated_) onFileActivated_(path);
        });
    }
    if (directory) {
        QAction* open = menu.addAction(QStringLiteral("Open folder"));
        connect(open, &QAction::triggered, this, [this, path] { navigateTo(path); });
        QAction* favorite = menu.addAction(QStringLiteral("Add to favorites"));
        connect(favorite, &QAction::triggered, this, [this, path] {
            if (!isFavorite(path)) {
                favoritePaths_.append(path);
                saveFavorites();
                refreshFavorites();
            }
        });
    }
    menu.addSeparator();
    QAction* show = menu.addAction(QStringLiteral("Show in File Explorer"));
    connect(show, &QAction::triggered, this, [path] {
        const QFileInfo info(path);
        QDesktopServices::openUrl(
            QUrl::fromLocalFile(info.isDir() ? path : info.absolutePath()));
    });
    menu.exec(view_->mapToGlobal(pos));
}

void FileBrowser::showFavoritesMenu(const QPoint& pos) {
    QListWidgetItem* item = favorites_->itemAt(pos);
    if (!item) return;
    const QString path = item->data(Qt::UserRole).toString();
    QMenu menu(this);
    QAction* open = menu.addAction(QStringLiteral("Open folder"));
    connect(open, &QAction::triggered, this, [this, path] { navigateTo(path); });
    QAction* remove = menu.addAction(QStringLiteral("Remove from favorites"));
    connect(remove, &QAction::triggered, this, [this, path] { removeFavorite(path); });
    menu.addSeparator();
    QAction* show = menu.addAction(QStringLiteral("Show in File Explorer"));
    connect(show, &QAction::triggered, this, [path] {
        const QFileInfo info(path);
        QDesktopServices::openUrl(
            QUrl::fromLocalFile(info.isDir() ? path : info.absolutePath()));
    });
    menu.exec(favorites_->mapToGlobal(pos));
}

} // namespace rona::ui
