#pragma once

#include <QColor>
#include <QDialog>
#include <QHash>
#include <QString>

#include <map>
#include <string>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace rona::ui {

/// Editor for user-created themes. Starts from a base palette, lets the user pick each
/// semantic colour role, and saves the result to `<settingsDir>/themes.json`. When opened
/// for an existing custom theme it updates or deletes that theme; otherwise Save creates a
/// new custom theme.
class ThemeEditorDialog : public QDialog {
public:
    ThemeEditorDialog(const QString& baseThemeId, const QString& existingCustomId,
                      QWidget* parent = nullptr);

    QString savedThemeId() const { return savedThemeId_; }
    bool themeDeleted() const { return themeDeleted_; }

private:
    void loadColorsFromTheme(const QString& themeId);
    void refreshColorWidgets();
    void refreshPreview();
    void pickColor(const QString& roleKey);
    void saveTheme(bool saveAsNew);
    void deleteTheme();

    QString existingId_;
    QString savedThemeId_;
    bool themeDeleted_ = false;
    bool loading_ = false;
    std::map<std::string, QColor> colors_;
    QLineEdit* nameEdit_ = nullptr;
    QComboBox* baseCombo_ = nullptr;
    QHash<QString, QPushButton*> swatchButtons_;
    QHash<QString, QLabel*> previewSwatches_;
};

} // namespace rona::ui
