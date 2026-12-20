#pragma once

#include <QObject>
#include <QHash>
#include <QVariantList>

#include "streaming/splitscreen/splitsessionhost.h"

class ComputerManager;
class SplitScreenCommandLineParser;
class StreamingPreferences;

// QML front end of split screen (see streaming/splitscreen/): the hosts, apps
// and codecs each side can use, the shared streaming profile, control
// assignment, and starting the session.
//
// Every connected gamepad, plus keyboard and mouse, belongs to the first side
// (left or top), the second side (right or bottom) or neither. Gamepads come
// from SdlGamepadKeyNavigation, which keeps navigating the menu and reports
// which physical gamepad asked to change sides.
class SplitScreenManager : public QObject
{
    Q_OBJECT

public:
    explicit SplitScreenManager(StreamingPreferences* preferences, QObject* parent = nullptr);

    // 0: vertical divider (left/right), 1: horizontal divider (top/bottom)
    Q_PROPERTY(int layout READ layout WRITE setLayout NOTIFY layoutChanged)
    // [{ id, name, keyboardMouse, side }], side -1 (none), 0 (first), 1 (second)
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)

    int layout() const { return m_Layout; }
    void setLayout(int layout);
    QVariantList devices() const;

    // The connected gamepads, [{ id (SDL device path), name }]
    Q_INVOKABLE void setGamepads(const QVariantList& gamepads);
    // direction < 0 moves toward the first side, > 0 toward the second
    Q_INVOKABLE void moveDevice(const QString& id, int direction);
    // Neither, first, second, neither, ...
    Q_INVOKABLE void cycleDevice(const QString& id);

    // [{ id, name, online, linkMbps }] for paired hosts (0 for unknown links)
    Q_INVOKABLE QVariantList hosts(ComputerManager* manager) const;
    // [{ id, name }] for the visible apps of `uuid`
    Q_INVOKABLE QVariantList apps(ComputerManager* manager, const QString& uuid) const;
    // [{ id, name }] for the streaming profiles
    Q_INVOKABLE QVariantList profiles() const;
    Q_INVOKABLE QVariantList codecs() const;
    // Full profile settings and the two halves of its video budget.
    Q_INVOKABLE QVariantMap profileVideoSettings(const QString& profileId, int layout) const;
    Q_INVOKABLE int limitedBitrateKbps(int requestedKbps, int linkMbps) const;

    // The choices made for a side last time (or sensible defaults)
    Q_INVOKABLE QString lastHost(int side) const;
    Q_INVOKABLE int lastApp(int side) const;
    Q_INVOKABLE QString lastProfile() const;
    Q_INVOKABLE QString lastCodec(int side) const;
    Q_INVOKABLE void rememberProfile(const QString& profile);
    Q_INVOKABLE void rememberSide(int side, const QString& host, int app, const QString& codec);

    // Checks a start request; returns user-facing text, empty if valid.
    Q_INVOKABLE QString validate(const QString& firstHost, int firstApp,
                                 const QString& secondHost, int secondApp) const;

    // Runs the session to completion (blocks like Session::exec()). The
    // caller hides the Qt window and stops gamepad navigation first. Returns
    // error text, empty on success.
    Q_INVOKABLE QString start(ComputerManager* manager, QObject* qtWindow,
                              const QString& profile,
                              const QString& firstHost, int firstApp, const QString& firstCodec,
                              const QString& secondHost, int secondApp, const QString& secondCodec);

    // `pyrolight splitscreen`: hosts and apps as given (each child resolves
    // its own), gamepads assigned in connection order, alternating sides.
    // Returns false with `error` set for an unknown profile.
    static bool configFromCommandLine(const SplitScreenCommandLineParser& parser,
                                      StreamingPreferences* preferences,
                                      SplitScreen::SessionConfig& config, QString& error);

signals:
    void layoutChanged();
    void devicesChanged();

private:
    struct Gamepad {
        QString id;
        QString name;
    };

    void setSide(const QString& id, int side);
    QString nameOfApp(ComputerManager* manager, const QString& uuid, int appId) const;
    QString nameOfHost(ComputerManager* manager, const QString& uuid) const;
    // A profile ID from an ID or a name (case-insensitive), or empty
    static QString findProfile(StreamingPreferences* preferences, const QString& idOrName);
    StreamingPreferences* m_Preferences;
    int m_Layout;
    QList<Gamepad> m_Gamepads;
    // Assignments survive reconnects and repeated visits (by device id)
    QHash<QString, int> m_Sides;
};
