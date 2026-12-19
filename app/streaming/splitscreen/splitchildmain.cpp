#include "splitchildmain.h"

#include "splitchild.h"

#include "backend/computermanager.h"
#include "cli/startstream.h"
#include "settings/streamingpreferences.h"
#include "streaming/session.h"

#include <QCoreApplication>
#include <QTimer>

#include <memory>

namespace SplitScreen {

void applyChildPreferences(StreamingPreferences* preferences)
{
    preferences->windowMode = StreamingPreferences::WM_WINDOWED;
    preferences->enableVsync = false;
    preferences->framePacing = false;
    preferences->enableVrr = false;
    preferences->enableHdr = false;
    preferences->absoluteMouseMode = false;
}

void startChildStream(CliStartStream::Launcher* launcher)
{
    ChildLink* link = ChildLink::get();
    Q_ASSERT(link != nullptr);

    // The first error a stream reports is the one worth showing
    auto error = std::make_shared<QString>();
    auto fail = [link, error](const QString& text) {
        if (error->isEmpty()) {
            *error = text;
        }
        link->sendStatus(ChildState::Failed, *error);
    };

    link->sendStatus(ChildState::Connecting, QCoreApplication::translate("SplitScreen", "Connecting..."));

    QObject::connect(launcher, &CliStartStream::Launcher::searchingComputer, launcher, [link] {
        link->sendStatus(ChildState::Connecting, QCoreApplication::translate("SplitScreen", "Establishing connection to PC..."));
    });
    QObject::connect(launcher, &CliStartStream::Launcher::searchingApp, launcher, [link] {
        link->sendStatus(ChildState::Connecting, QCoreApplication::translate("SplitScreen", "Loading app list..."));
    });
    QObject::connect(launcher, &CliStartStream::Launcher::appQuitRequired, launcher, [fail](const QString& appName) {
        // Switching apps needs a confirmation this window cannot ask for
        fail(QCoreApplication::translate("SplitScreen", "%1 is running on this PC. Quit it first to start a different app.").arg(appName));
        QCoreApplication::exit(1);
    });
    QObject::connect(launcher, &CliStartStream::Launcher::failed, launcher, [fail](const QString& text) {
        fail(text);
        QCoreApplication::exit(1);
    });

    QObject::connect(launcher, &CliStartStream::Launcher::sessionCreated, launcher,
                     [link, error, fail](const QString& appName, Session* session) {
        link->sendStatus(ChildState::Starting, QCoreApplication::translate("SplitScreen", "Starting %1...").arg(appName));

        QObject::connect(session, &Session::stageStarting, session, [link](const QString& stage) {
            link->sendStatus(ChildState::Starting, QCoreApplication::translate("SplitScreen", "Starting %1...").arg(stage));
        });
        QObject::connect(session, &Session::stageFailed, session, [fail](const QString& stage, int errorCode, const QString& failingPorts) {
            QString text = QCoreApplication::translate("SplitScreen", "Starting %1 failed: Error %2").arg(stage).arg(errorCode);
            if (!failingPorts.isEmpty()) {
                text += "\n" + QCoreApplication::translate("SplitScreen", "Check your firewall and port forwarding rules for port(s): %1").arg(failingPorts);
            }
            fail(text);
        });
        QObject::connect(session, &Session::displayLaunchError, session, [fail](const QString& text) {
            fail(text);
        });
        QObject::connect(session, &Session::connectionStarted, session, [link] {
            link->sendStatus(ChildState::Streaming, QString());
        });
        QObject::connect(session, &Session::sessionFinished, session, [link, error](int) {
            if (error->isEmpty()) {
                link->sendStatus(ChildState::Ended, QCoreApplication::translate("SplitScreen", "Stream ended"));
            }
        });
        QObject::connect(session, &Session::readyForDeletion, session, [error] {
            QCoreApplication::exit(error->isEmpty() ? 0 : 1);
        });

        // Start after the launcher's signal handlers have returned
        QTimer::singleShot(0, session, [session, fail] {
            if (!session->initialize(nullptr)) {
                fail(QCoreApplication::translate("SplitScreen", "Unable to start the stream"));
                QCoreApplication::exit(1);
                return;
            }
            session->start();
        });
    });

    // Start after the event loop so immediate failures can exit it
    QTimer::singleShot(0, launcher, [launcher] {
        launcher->execute(new ComputerManager(StreamingPreferences::get()));
    });
}

}
