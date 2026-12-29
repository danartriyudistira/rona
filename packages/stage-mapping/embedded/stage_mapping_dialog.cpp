#include "stage_mapping_dialog.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "rona/ui/theme.h"
#include "stage_editor_widget.h"
#include "stage_mapping/project.h"

namespace rona::stage {

StageMappingDialog::StageMappingDialog(
    const std::string& ronaProjectPath, const rona::core::StageMappingRef& initialRef,
    std::function<void(const rona::core::StageMappingRef&)> onRefChanged, QWidget* parent)
    : QDialog(parent),
      ronaProjectPath_(ronaProjectPath),
      ref_(initialRef),
      onRefChanged_(std::move(onRefChanged)) {
    setWindowTitle(QStringLiteral("Advanced Display - Rona Stage Mapping"));
    resize(1180, 760);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto* title = new QLabel(
        QStringLiteral("Rona Stage Mapping  /  Advanced Display   —   tabs: Stage / Input / Output"),
        this);
    root->addWidget(title);

    refLabel_ = new QLabel(this);
    refLabel_->setWordWrap(true);
    root->addWidget(refLabel_);

    editor_ = new StageEditorWidget(this);
    editor_->setEmbeddedMode(true);
    root->addWidget(editor_, 1);

    auto* refRow = new QHBoxLayout();
    linkCheck_ = new QCheckBox(QStringLiteral("Link .rsm in this .rona project"), this);
    linkCheck_->setChecked(ref_.advancedDisplay || !ref_.projectPath.empty());
    autoConnectCheck_ =
        new QCheckBox(QStringLiteral("Auto-connect Rona Output when Advanced Display opens"), this);
    autoConnectCheck_->setChecked(ref_.autoConnect);
    auto* closeButton = new QPushButton(QStringLiteral("Close"), this);
    refRow->addWidget(linkCheck_);
    refRow->addWidget(autoConnectCheck_);
    refRow->addStretch(1);
    refRow->addWidget(closeButton);
    root->addLayout(refRow);

    applyTheme();
    connect(closeButton, &QPushButton::clicked, this, &QDialog::close);
    connect(linkCheck_, &QCheckBox::toggled, this, [this](bool on) {
        ref_.advancedDisplay = on;
        pushReference();
    });
    connect(autoConnectCheck_, &QCheckBox::toggled, this, [this](bool on) {
        ref_.autoConnect = on;
        pushReference();
    });
    connect(editor_, &StageEditorWidget::destroyed, this, [this] { pushReference(); });

    editor_->setProjectPathCallback([this](const std::string& rsmPath) {
        ref_.projectPath = referencePathForRona(ronaProjectPath_, rsmPath);
        if (linkCheck_) {
            const QSignalBlocker block(linkCheck_);
            linkCheck_->setChecked(!ref_.projectPath.empty());
        }
        ref_.advancedDisplay = linkCheck_ ? linkCheck_->isChecked() : true;
        pushReference();
    });

    if (!ref_.projectPath.empty()) {
        const std::string resolved = resolveRsmPath(ronaProjectPath_, ref_.projectPath);
        QString error;
        if (!editor_->loadProjectFile(QString::fromStdString(resolved), &error)) {
            editor_->setInfoText(
                QStringLiteral("Linked .rsm unavailable: %1 (%2)")
                    .arg(QString::fromStdString(ref_.projectPath), error));
        } else if (ref_.advancedDisplay && ref_.autoConnect) {
            editor_->setPublishRonaOutput(true);
        }
    } else {
        editor_->setProject(makeDefaultProject());
        editor_->setInfoText(QStringLiteral("No .rsm linked yet. Save As to create one."));
    }
    pushReference();
}

StageMappingDialog::~StageMappingDialog() {
    if (editor_) editor_->shutdownOutputs();
}

void StageMappingDialog::applyTheme() {
    // RONA UI rule: every color comes from active theme tokens via themedCss/applyStoredStyle.
    const QString css =
        QStringLiteral("QDialog{background:%1;color:%2;}"
                       "QLabel{color:%2;font-size:11px;}"
                       "QPushButton{border:1px solid %3;background:%4;color:%2;padding:4px 10px;}"
                       "QPushButton:hover{background:%5;}"
                       "QCheckBox{color:%2;}"
                       "QListWidget{background:%6;border:1px solid %3;color:%2;}"
                       "QLineEdit,QComboBox{background:%6;border:1px solid %3;color:%2;}")
            .arg(ui::token("bg.window").name(), ui::token("text.primary").name(),
                 ui::token("border").name(), ui::token("bg.panel").name(),
                 ui::token("bg.sectionHover").name(), ui::token("bg.input").name());
    ui::applyStoredStyle(this, css);
}

void StageMappingDialog::pushReference() {
    if (linkCheck_) {
        if (!linkCheck_->isChecked()) {
            ref_.advancedDisplay = false;
        } else if (!ref_.projectPath.empty()) {
            ref_.advancedDisplay = true;
        }
    }
    if (refLabel_) {
        refLabel_->setText(
            QStringLiteral("Linked project: %1   |   Advanced Display: %2   |   Auto-connect: %3")
                .arg(ref_.projectPath.empty() ? QStringLiteral("(none)")
                                             : QString::fromStdString(ref_.projectPath))
                .arg(ref_.advancedDisplay ? QStringLiteral("on") : QStringLiteral("off"))
                .arg(ref_.autoConnect ? QStringLiteral("on") : QStringLiteral("off")));
    }
    if (onRefChanged_) onRefChanged_(ref_);
}

} // namespace rona::stage
