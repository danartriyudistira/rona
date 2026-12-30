#include "qt_displays.h"

#include <QGuiApplication>
#include <QScreen>

#include "stage_mapping/defaults.h"
#include "stage_mapping/project.h"

namespace rona::stage {

std::vector<DisplayDef> enumerateQtDisplays() {
    std::vector<DisplayDef> displays;
    const QList<QScreen*> screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) {
        QScreen* screen = screens[i];
        if (!screen) continue;
        const QRect geometry = screen->geometry();
        DisplayDef def;
        def.name = screen->name().isEmpty()
                       ? QStringLiteral("Display %1").arg(i + 1).toStdString()
                       : screen->name().toStdString();
        def.index = i;
        def.outputType = ScreenOutputType::Display;
        def.outputName = screen->name().toStdString();
        def.x = geometry.x();
        def.y = geometry.y();
        def.width = geometry.width();
        def.height = geometry.height();
        def.enabled = true;
        def.primary = screen == QGuiApplication::primaryScreen();
        displays.push_back(def);
    }
    if (displays.empty()) {
        DisplayDef fallback;
        fallback.name = "Display 1";
        fallback.index = 0;
        fallback.width = defaults::kScreenWidth;
        fallback.height = defaults::kScreenHeight;
        fallback.enabled = true;
        fallback.primary = true;
        displays.push_back(fallback);
    }
    return displays;
}

void refreshProjectDisplaysFromQt(StageProject& project) {
    syncDisplayTopology(project, enumerateQtDisplays());
}

} // namespace rona::stage
