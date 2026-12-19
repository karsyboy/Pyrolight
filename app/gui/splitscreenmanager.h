#pragma once

#include <QObject>
#include <QHash>
#include <QTimer>
#include <QVariantList>

#include "SDL_compat.h"

#include "streaming/splitscreen/splitsessionhost.h"

class ComputerManager;
class SplitScreenCommandLineParser;
class StreamingPreferences;

// QML front end of split screen (see streaming/splitscreen/). Lists hosts and
// apps for each side, runs input assignment and starts the session.
//
// Assignment: every connected gamepad, plus keyboard and mouse, is placed on
// the first side (left or top), the second side (right or bottom) or neither.
// While assignment is active this object owns SDL gamepad input (Qt gamepad
// navigation must be disabled): moving a gamepad's d-pad or left stick
// toward a side moves that gamepad, A confirms and B goes back.
class SplitScreenManager : public QObject
{
    Q_OBJECT

public:
    explicit SplitScreenManager(StreamingPreferences* preferences, QObject* parent = nullptr);
    ~SplitScreenManager();

    // 0: vertical divider (left/right), 1: horizontal divider (top/bottom)
    Q_PROPERTY(int layout READ layout WRITE setLayout NOTIFY layoutChanged)
    // [{ id, name, keyboardMouse, side }], side -1 (none), 0 (first), 1 (second)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)
    // Each side's stream resolution, e.g. "960x1080"
    Q_PROPERTY(QString sideResolution READ sideResolution NOTIFY layoutChanged)

    int layout() const { return m_Layout; }
    void setLayout(int layout);
    QVariantList devices() const;
    QString sideResolution() const;

    // [{ uuid, name, online, paired }] for paired hosts
    Q_INVOKABLE QVariantList hosts(ComputerManager* manager) const;
    // [{ id, name }] for the visible apps of `uuid`
    Q_INVOKABLE QVariantList apps(ComputerManager* manager, const QString& uuid) const;

    Q_INVOKABLE QString lastHost(int side) const;
    Q_INVOKABLE int lastApp(int side) const;

    Q_INVOKABLE void beginAssignment();
    Q_INVOKABLE void endAssignment();
    // direction < 0 moves toward the first side, > 0 toward the second
    Q_INVOKABLE void moveDevice(const QString& id, int direction);
    Q_INVOKABLE bool hasAssignedInput() const;

    // Checks a start request; returns user-facing text, empty if valid.
    Q_INVOKABLE QString validate(const QString& firstHost, int firstApp,
                                 const QString& secondHost, int secondApp) const;

    // Runs the session to completion (blocks like Session::exec()). The
    // caller hides the Qt window first. Returns error text, empty on success.
    Q_INVOKABLE QString start(ComputerManager* manager, QObject* qtWindow,
                              const QString& firstHost, int firstApp,
                              const QString& secondHost, int secondApp);

    // `pyrolight splitscreen`: hosts and apps as given (each child resolves
    // its own), gamepads assigned in connection order, alternating sides.
    static SplitScreen::SessionConfig configFromCommandLine(const SplitScreenCommandLineParser& parser,
                                                           StreamingPreferences* preferences);

signals:
    void layoutChanged();
    void devicesChanged();
    void gamepadAccept();
    void gamepadBack();

private slots:
    void pollGamepads();

private:
    struct Device {
        QString id;    // SDL device path, or "keyboard-mouse"
        QString name;
        SDL_JoystickID instanceId = -1;
        SDL_GameController* controller = nullptr;
    };

    void openGamepad(int deviceIndex);
    void closeGamepads();
    void move(const QString& id, int direction);
    QString nameOfApp(ComputerManager* manager, const QString& uuid, int appId) const;
    QString nameOfHost(ComputerManager* manager, const QString& uuid) const;

    StreamingPreferences* m_Preferences;
    int m_Layout;
    QList<Device> m_Gamepads;
    // Assignments survive reconnects and repeated visits (by device id)
    QHash<QString, int> m_Sides;
    QTimer m_PollTimer;
    bool m_Assigning = false;
    QHash<SDL_JoystickID, Uint32> m_LastAxisMove;
};
