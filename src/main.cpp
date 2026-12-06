#include <QApplication>
#include <QLabel>
#include <QMainWindow>
#include <QVBoxLayout>
#include <QWidget>

#include "platform/obs_host.h"
#include "platform/paths.h"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Rona"));
    QApplication::setApplicationDisplayName(QStringLiteral("Rona"));
    QApplication::setOrganizationName(QStringLiteral("Rona"));

    rona::Paths::ensure();

    rona::ObsHost host;
    const bool obs = host.start();

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("Rona"));

    auto* central = new QWidget(&window);
    auto* layout = new QVBoxLayout(central);
    auto* status = new QLabel(central);
    status->setAlignment(Qt::AlignCenter);
    status->setText(obs ? QStringLiteral("Rona — libobs running")
                        : QStringLiteral("Rona — UI shell (libobs not linked)"));
    layout->addWidget(status);
    window.setCentralWidget(central);
    window.resize(1280, 720);
    window.show();

    const int rc = app.exec();
    host.stop();
    return rc;
}
