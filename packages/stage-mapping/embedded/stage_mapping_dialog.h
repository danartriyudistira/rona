#pragma once

#include <QDialog>

#include <functional>
#include <string>

#include "rona/domain/model.h"

class QCheckBox;
class QLabel;

namespace rona::stage {

class StageEditorWidget;

/// Embedded / Advanced Display entry point inside RONA. It edits a `.rsm` document through
/// the shared StageEditorWidget, stores the reference in the `.rona` composition and can
/// publish RONA's live canvas to the shared-memory Rona Output channel.
class StageMappingDialog : public QDialog {
public:
    StageMappingDialog(const std::string& ronaProjectPath,
                       const rona::core::StageMappingRef& initialRef,
                       std::function<void(const rona::core::StageMappingRef&)> onRefChanged,
                       QWidget* parent = nullptr);
    ~StageMappingDialog() override;

private:
    void applyTheme();
    void pushReference();

    std::string ronaProjectPath_;
    rona::core::StageMappingRef ref_;
    std::function<void(const rona::core::StageMappingRef&)> onRefChanged_;
    StageEditorWidget* editor_ = nullptr;
    QLabel* refLabel_ = nullptr;
    QCheckBox* linkCheck_ = nullptr;
    QCheckBox* autoConnectCheck_ = nullptr;
};

} // namespace rona::stage
