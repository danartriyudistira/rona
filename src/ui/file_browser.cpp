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
#include <QSettings>
#include <QSignalBlocker>
#include <QSortFilterProxyModel>
#include <QStandardPaths>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace rona::ui {
namespace {

bool isSupportedFile(const QString& path) {
    static const QStringList suffixes = {
        "mov", "mp4",  "m4v",  "mkv",  "webm", "avi",  "mxf",  "mp3", "wav",
        "ogg", "aac",  "flac", "m4a",  "opus", "png",  "jpg",  "jpeg", "gif",
        "webp", "bmp",  "html", "htm"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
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
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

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
    root->addWidget(side);

    // --- navigation and files ---------------------------------------------
    auto* main = new QVBoxLayout();
    main->setContentsMargins(0, 0, 0, 0);
    main->setSpacing(4);

    auto* navigation = new QHBoxLayout();
    navigation->setSpacing(4);
    auto* back = new QToolButton(this);
    back->setText(QStringLiteral("Back"));
    back->setToolTip(QStringLiteral("Previous folder"));
    auto* up = new QToolButton(this);
    up->setText(QStringLiteral("Up"));
    up->setToolTip(QStringLiteral("Parent folder"));
    auto* home = new QToolButton(this);
    home->setText(QStringLiteral("Home"));
    home->setToolTip(QStringLiteral("Media folder"));
    const QString navStyle = QStringLiteral(
        "QToolButton{border:1px solid #232326;border-radius:3px;background:#101012;"
        "color:#D8D8DC;font-size:10px;padding:2px 7px;}"
        "QToolButton:hover{color:#80FFD2;border-color:#80FFD2;}");
    back->setStyleSheet(navStyle);
    up->setStyleSheet(navStyle);
    home->setStyleSheet(navStyle);
    navigation->addWidget(back);
    navigation->addWidget(up);
    navigation->addWidget(home);

    pathEdit_ = new QLineEdit(this);
    pathEdit_->setPlaceholderText(QStringLiteral("Folder path"));
    pathEdit_->setStyleSheet(QStringLiteral(
        "QLineEdit{border:1px solid #232326;border-radius:3px;background:#101012;"
        "color:#D8D8DC;font-size:10px;padding:2px 5px;}"));
    navigation->addWidget(pathEdit_, 1);
    main->addLayout(navigation);

    auto* filters = new QHBoxLayout();
    filters->setSpacing(6);
    searchEdit_ = new QLineEdit(this);
    searchEdit_->setPlaceholderText(QStringLiteral("Search media..."));
    searchEdit_->setStyleSheet(QStringLiteral(
        "QLineEdit{border:1px solid #232326;border-radius:3px;background:#101012;"
        "color:#D8D8DC;font-size:10px;padding:2px 5px;}"));
    mediaOnly_ = new QCheckBox(QStringLiteral("Media only"), this);
    mediaOnly_->setChecked(true);
    mediaOnly_->setStyleSheet(QStringLiteral("color:#8E8E93;font-size:10px;"));
    auto* hint = new QLabel(QStringLiteral("drag to a cell · double-click to add"), this);
    hint->setStyleSheet(QStringLiteral("color:#6E6E73;font-size:9px;"));
    filters->addWidget(searchEdit_, 1);
    filters->addWidget(mediaOnly_);
    filters->addWidget(hint);
    main->addLayout(filters);

    view_ = new QListView(this);
    view_->setViewMode(QListView::IconMode);
    view_->setFlow(QListView::LeftToRight);
    view_->setWrapping(true);
    view_->setResizeMode(QListView::Adjust);
    view_->setMovement(QListView::Static);
    view_->setUniformItemSizes(true);
    view_->setGridSize(QSize(104, 82));
    view_->setIconSize(QSize(48, 48));
    view_->setWordWrap(true);
    view_->setTextElideMode(Qt::ElideMiddle);
    view_->setSelectionMode(QAbstractItemView::SingleSelection);
    view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view_->setDragEnabled(true);
    view_->setDragDropMode(QAbstractItemView::DragOnly);
    view_->setDefaultDropAction(Qt::CopyAction);
    view_->setAcceptDrops(false);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    view_->setStyleSheet(QStringLiteral(
        "QListView{background:#0D0D0E;border:1px solid #232326;border-radius:4px;"
        "color:#D8D8DC;font-size:10px;outline:none;}"
        "QListView::item{padding:3px;}"
        "QListView::item:selected{background:#17302B;color:#8EF6EC;border-radius:4px;}"));
    main->addWidget(view_, 1);
    root->addLayout(main, 1);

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
