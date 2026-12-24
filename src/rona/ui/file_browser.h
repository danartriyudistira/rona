#pragma once

#include <QModelIndex>
#include <QStringList>
#include <QWidget>

#include <functional>

class QCheckBox;
class QFileSystemModel;
class QLineEdit;
class QListView;
class QListWidget;
class QToolButton;

namespace rona::ui {

class FileFilterProxy;

/// In-app file browser used by the bottom panel's Files tab. Shows folders and
/// supported media/images, supports dragging files onto clip cells, and keeps a
/// persistent favorites list for quick folder access.
class FileBrowser : public QWidget {
public:
    explicit FileBrowser(QWidget* parent = nullptr);

    void setOnFileActivated(std::function<void(const QString&)> callback);
    /// Called from the file context menu when the user picks Convert to HAP.
    void setOnConvertToHap(std::function<void(const QString&)> callback);

private:
    bool navigateTo(const QString& path, bool pushHistory = true);
    void activateIndex(const QModelIndex& proxyIndex);
    void refreshFavorites();
    void loadFavorites();
    void saveFavorites();
    void toggleFavorite();
    void removeFavorite(const QString& path);
    bool isFavorite(const QString& path) const;
    void updateFavoriteButton();
    void showViewMenu(const QPoint& pos);
    void showFavoritesMenu(const QPoint& pos);

    QFileSystemModel* model_ = nullptr;
    FileFilterProxy* proxy_ = nullptr;
    QListView* view_ = nullptr;
    QLineEdit* pathEdit_ = nullptr;
    QLineEdit* searchEdit_ = nullptr;
    QListWidget* favorites_ = nullptr;
    QToolButton* favoriteButton_ = nullptr;
    QCheckBox* mediaOnly_ = nullptr;
    bool gridView_ = false;

    QStringList favoritePaths_;
    QStringList history_;
    QString currentPath_;
    std::function<void(const QString&)> onFileActivated_;
    std::function<void(const QString&)> onConvertToHap_;
};

} // namespace rona::ui
