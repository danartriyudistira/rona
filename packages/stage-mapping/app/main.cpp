#include <QApplication>
#include <QMainWindow>
#include <QStringList>

#include "stage_editor_widget.h"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Rona Stage Mapping"));
    QApplication::setApplicationDisplayName(QStringLiteral("Rona Stage Mapping"));
    QApplication::setOrganizationName(QStringLiteral("Rona"));

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("Rona Stage Mapping - Standalone"));
    auto* editor = new rona::stage::StageEditorWidget(&window);
    window.setCentralWidget(editor);
    window.resize(1280, 800);

    const QStringList args = QCoreApplication::arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString arg = args.at(i);
        if (arg == QStringLiteral("--project") || arg == QStringLiteral("--rsm")) {
            if (i + 1 < args.size()) editor->loadProjectFile(args.at(++i));
        } else if (!arg.startsWith(QStringLiteral("--"))) {
            editor->loadProjectFile(arg);
        }
    }

    window.show();
    return app.exec();
}
