#include "rona/ui/theme_editor_dialog.h"

#include <QColorDialog>
#include <QComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWidget>

#include "rona/ui/theme.h"

namespace rona::ui {

ThemeEditorDialog::ThemeEditorDialog(const QString& baseThemeId,
                                     const QString& existingCustomId, QWidget* parent)
    : QDialog(parent), existingId_(existingCustomId.trimmed()) {
    const bool editing = !existingId_.isEmpty();
    setWindowTitle(editing ? QStringLiteral("Edit Custom Theme") : QStringLiteral("Custom Theme"));
    resize(660, 660);
    setMinimumWidth(620);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto* title = new QLabel(editing ? QStringLiteral("Edit Custom Theme")
                                     : QStringLiteral("Create Custom Theme"),
                             this);
    ui::applyStoredStyle(title,
                         QStringLiteral("color:#E8FFF8;font-size:16px;font-weight:600;"));
    root->addWidget(title);

    auto* intro = new QLabel(
        QStringLiteral("Mulai dari tema bawaan, lalu ubah warna per peran (surface, teks, "
                       "accent, status, fader). Semua perubahan disimpan sebagai tema custom "
                       "di themes.json milik pengguna; tema bawaan tidak diubah."),
        this);
    intro->setWordWrap(true);
    ui::applyStoredStyle(intro, QStringLiteral("color:#8E8E93;font-size:10px;"));
    root->addWidget(intro);

    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignLeft);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    nameEdit_ = new QLineEdit(this);
    nameEdit_->setMaxLength(64);
    nameEdit_->setPlaceholderText(QStringLiteral("My Custom Theme"));
    form->addRow(QStringLiteral("Theme name"), nameEdit_);

    baseCombo_ = new QComboBox(this);
    baseCombo_->setMinimumWidth(260);
    QString baseId = baseThemeId.trimmed();
    QString storedBase;
    std::map<std::string, QString> storedColors;
    if (editing) {
        QString storedName;
        if (customThemeDefinition(existingId_, storedName, storedBase, storedColors)) {
            nameEdit_->setText(storedName);
            if (!storedBase.isEmpty()) baseId = storedBase;
        }
    }
    for (const ThemeInfo& info : ui::availableThemes()) {
        const QString id = QString::fromLatin1(info.id);
        if (ui::isCustomTheme(id)) continue; // custom themes are built on built-in palettes
        baseCombo_->addItem(QString::fromLatin1(info.name), id);
    }
    int baseIndex = baseCombo_->findData(baseId);
    if (baseIndex < 0)
        baseIndex = baseCombo_->findData(QStringLiteral("rona_monochrome"));
    baseCombo_->setCurrentIndex(baseIndex >= 0 ? baseIndex : 0);
    form->addRow(QStringLiteral("Base palette"), baseCombo_);
    root->addLayout(form);

    if (!editing) {
        const QString baseName = baseCombo_->currentText();
        nameEdit_->setText(QStringLiteral("My %1").arg(baseName));
    }

    // Quick preview strip for the most visible semantic roles.
    auto* previewRow = new QHBoxLayout();
    previewRow->setSpacing(6);
    auto* previewLabel = new QLabel(QStringLiteral("Preview"), this);
    ui::applyStoredStyle(previewLabel, QStringLiteral("color:#8E8E93;font-size:10px;"));
    previewRow->addWidget(previewLabel);
    for (const char* role : {"window", "panel", "accent", "text", "preview", "queue", "error",
                             "faderAudio"}) {
        auto* swatch = new QLabel(this);
        swatch->setFixedSize(30, 14);
        previewSwatches_.insert(QString::fromLatin1(role), swatch);
        previewRow->addWidget(swatch);
    }
    previewRow->addStretch();
    root->addLayout(previewRow);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(QStringLiteral(
        "QScrollArea{background:transparent;border:none;}"
        "QScrollArea > QWidget > QWidget{background:transparent;}"));
    auto* colorsHost = new QWidget(scroll);
    auto* grid = new QGridLayout(colorsHost);
    grid->setContentsMargins(4, 4, 4, 4);
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(5);

    const auto& roles = ui::themeColorRoles();
    for (size_t i = 0; i < roles.size(); ++i) {
        const QString key = QString::fromLatin1(roles[i].key);
        auto* cell = new QWidget(colorsHost);
        auto* row = new QHBoxLayout(cell);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(6);
        auto* label = new QLabel(QString::fromLatin1(roles[i].label), cell);
        ui::applyStoredStyle(label, QStringLiteral("color:#C8C8CE;font-size:10px;"));
        label->setMinimumWidth(132);
        auto* button = new QPushButton(cell);
        button->setFixedSize(108, 22);
        button->setCursor(Qt::PointingHandCursor);
        button->setToolTip(QStringLiteral("Click to choose a colour"));
        swatchButtons_.insert(key, button);
        connect(button, &QPushButton::clicked, this, [this, key] { pickColor(key); });
        row->addWidget(label, 1);
        row->addWidget(button);
        grid->addWidget(cell, static_cast<int>(i / 2), static_cast<int>(i % 2));
    }
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    scroll->setWidget(colorsHost);
    root->addWidget(scroll, 1);

    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(6);
    if (editing) {
        auto* remove = new QPushButton(QStringLiteral("Delete Theme"), this);
        connect(remove, &QPushButton::clicked, this, [this] { deleteTheme(); });
        buttons->addWidget(remove);
    }
    buttons->addStretch();
    if (editing) {
        auto* saveCopy = new QPushButton(QStringLiteral("Save as New"), this);
        connect(saveCopy, &QPushButton::clicked, this, [this] { saveTheme(true); });
        buttons->addWidget(saveCopy);
    }
    auto* cancel = new QPushButton(QStringLiteral("Cancel"), this);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancel);
    auto* save = new QPushButton(QStringLiteral("Save Theme"), this);
    save->setDefault(true);
    connect(save, &QPushButton::clicked, this, [this] { saveTheme(false); });
    buttons->addWidget(save);
    root->addLayout(buttons);

    // Initial colours: existing custom definition if editing, otherwise the base palette.
    loadColorsFromTheme(baseCombo_->currentData().toString());
    if (editing) {
        for (const auto& [roleKey, hex] : storedColors) {
            const QColor color(hex);
            if (color.isValid()) colors_[roleKey] = color;
        }
    }
    refreshColorWidgets();
    refreshPreview();

    connect(baseCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) {
                if (loading_) return;
                loadColorsFromTheme(baseCombo_->currentData().toString());
                refreshColorWidgets();
                refreshPreview();
            });
}

void ThemeEditorDialog::loadColorsFromTheme(const QString& themeId) {
    loading_ = true;
    colors_.clear();
    for (const ThemeColorRole& role : ui::themeColorRoles()) {
        const QColor color = ui::themeRoleColor(themeId, role.key);
        if (color.isValid()) colors_[role.key] = color;
    }
    loading_ = false;
}

void ThemeEditorDialog::refreshColorWidgets() {
    for (const ThemeColorRole& role : ui::themeColorRoles()) {
        const QString key = QString::fromLatin1(role.key);
        QPushButton* button = swatchButtons_.value(key, nullptr);
        if (!button) continue;
        const QColor color = colors_.count(role.key) ? colors_[role.key] : QColor("#808080");
        const QString hex = color.name().toUpper();
        const QString text = color.lightnessF() > 0.55f ? QStringLiteral("#111111")
                                                        : QStringLiteral("#FFFFFF");
        button->setText(hex);
        button->setStyleSheet(
            QStringLiteral("QPushButton{background:%1;color:%2;border:1px solid #3A3B3F;"
                           "border-radius:3px;font-size:10px;padding:1px 4px;}"
                           "QPushButton:hover{border-color:#E8FFF8;}")
                .arg(hex, text));
    }
}

void ThemeEditorDialog::refreshPreview() {
    for (auto it = previewSwatches_.begin(); it != previewSwatches_.end(); ++it) {
        const std::string key = it.key().toStdString();
        const auto found = colors_.find(key);
        const QColor color = found != colors_.end() ? found->second : QColor("#808080");
        it.value()->setStyleSheet(
            QStringLiteral("background:%1;border:1px solid #3A3B3F;border-radius:2px;")
                .arg(color.name()));
    }
}

void ThemeEditorDialog::pickColor(const QString& roleKey) {
    const std::string key = roleKey.toStdString();
    const QColor current =
        colors_.count(key) ? colors_[key] : QColor(QStringLiteral("#808080"));
    QString label = roleKey;
    for (const ThemeColorRole& role : ui::themeColorRoles()) {
        if (roleKey == QLatin1String(role.key)) {
            label = QString::fromLatin1(role.label);
            break;
        }
    }
    const QColor chosen = QColorDialog::getColor(current, this, label);
    if (!chosen.isValid()) return;
    colors_[key] = chosen;
    refreshColorWidgets();
    refreshPreview();
}

void ThemeEditorDialog::saveTheme(bool saveAsNew) {
    const QString name = nameEdit_->text().trimmed();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Custom Theme"),
                             QStringLiteral("Nama tema tidak boleh kosong."));
        nameEdit_->setFocus();
        return;
    }
    std::map<std::string, QString> colorMap;
    for (const ThemeColorRole& role : ui::themeColorRoles()) {
        const auto it = colors_.find(role.key);
        if (it != colors_.end())
            colorMap[role.key] = it->second.name(QColor::HexRgb).toUpper();
    }
    QString error;
    const QString saved =
        ui::saveCustomTheme(saveAsNew ? QString() : existingId_, name,
                            baseCombo_->currentData().toString(), colorMap, &error);
    if (saved.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Custom Theme"),
                             error.isEmpty() ? QStringLiteral("Tema gagal disimpan.")
                                             : error);
        return;
    }
    savedThemeId_ = saved;
    accept();
}

void ThemeEditorDialog::deleteTheme() {
    if (existingId_.isEmpty()) return;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("Delete Custom Theme"),
        QStringLiteral("Hapus tema custom \"%1\"? Tema bawaan tidak terpengaruh.")
            .arg(nameEdit_->text().trimmed()));
    if (answer != QMessageBox::Yes) return;
    QString error;
    if (!ui::deleteCustomTheme(existingId_, &error)) {
        QMessageBox::warning(this, QStringLiteral("Delete Custom Theme"),
                             error.isEmpty() ? QStringLiteral("Tema gagal dihapus.") : error);
        return;
    }
    themeDeleted_ = true;
    savedThemeId_ = QStringLiteral("rona_monochrome");
    accept();
}

} // namespace rona::ui
