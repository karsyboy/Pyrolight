#include "splitscreenmanager.h"

#include "backend/computermanager.h"
#include "cli/commandlineparser.h"
#include "settings/mappingmanager.h"
#include "settings/streamingpreferences.h"
#include "streaming/session.h"
#include "streaming/splitscreen/splitsessionhost.h"

#include "SDL_compat.h"

#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QWindow>

#include <algorithm>

namespace {

const char* const k_KeyboardMouseId = "keyboard-mouse";
const char* const k_SettingsGroup = "splitscreen";

QString settingKey(const char* name, int side = -1)
{
    return side < 0 ? QString("%1/%2").arg(k_SettingsGroup, name)
                    : QString("%1/%2%3").arg(k_SettingsGroup, name).arg(side);
}

}

SplitScreenManager::SplitScreenManager(StreamingPreferences* preferences, QObject* parent) :
    QObject(parent),
    m_Preferences(preferences)
{
    QSettings settings;
    m_Layout = settings.value(settingKey("layout"), 0).toInt() == 1 ? 1 : 0;
    m_Sides[k_KeyboardMouseId] = qBound(-1, settings.value(settingKey("keyboardMouseSide"), -1).toInt(), 1);
}

void SplitScreenManager::setLayout(int layout)
{
    layout = layout == 1 ? 1 : 0;
    if (layout != m_Layout) {
        m_Layout = layout;
        QSettings().setValue(settingKey("layout"), m_Layout);
        emit layoutChanged();
    }
}

QVariantList SplitScreenManager::devices() const
{
    QVariantList list;
    for (const Gamepad& gamepad : m_Gamepads) {
        list.append(QVariantMap {
            { "id", gamepad.id },
            { "name", gamepad.name },
            { "keyboardMouse", false },
            { "side", m_Sides.value(gamepad.id, -1) },
        });
    }
    list.append(QVariantMap {
        { "id", k_KeyboardMouseId },
        { "name", tr("Keyboard and mouse") },
        { "keyboardMouse", true },
        { "side", m_Sides.value(k_KeyboardMouseId, -1) },
    });
    return list;
}

void SplitScreenManager::setGamepads(const QVariantList& gamepads)
{
    m_Gamepads.clear();
    for (const QVariant& gamepad : gamepads) {
        const QVariantMap map = gamepad.toMap();
        const QString id = map.value("id").toString();
        if (!id.isEmpty()) {
            m_Gamepads.append({ id, map.value("name").toString() });
        }
    }
    emit devicesChanged();
}

void SplitScreenManager::setSide(const QString& id, int side)
{
    m_Sides[id] = side;
    if (id == k_KeyboardMouseId) {
        QSettings().setValue(settingKey("keyboardMouseSide"), side);
    }
    emit devicesChanged();
}

void SplitScreenManager::moveDevice(const QString& id, int direction)
{
    if (direction == 0) {
        return;
    }
    const int side = m_Sides.value(id, -1);
    if (direction < 0) {
        setSide(id, side == 1 ? -1 : 0);
    }
    else {
        setSide(id, side == 0 ? -1 : 1);
    }
}

void SplitScreenManager::cycleDevice(const QString& id)
{
    const int side = m_Sides.value(id, -1);
    setSide(id, side == -1 ? 0 : side == 0 ? 1 : -1);
}

QVariantList SplitScreenManager::hosts(ComputerManager* manager) const
{
    QVariantList list;
    if (!manager) {
        return list;
    }

    QVector<NvComputer*> computers = manager->getComputers();
    std::sort(computers.begin(), computers.end(), [](NvComputer* a, NvComputer* b) {
        return a->name.compare(b->name, Qt::CaseInsensitive) < 0;
    });
    for (NvComputer* computer : computers) {
        QReadLocker lock(&computer->lock);
        if (computer->pairState != NvComputer::PS_PAIRED) {
            continue;
        }
        list.append(QVariantMap {
            { "id", computer->uuid },
            { "name", computer->name },
            { "online", computer->state == NvComputer::CS_ONLINE },
        });
    }
    return list;
}

QVariantList SplitScreenManager::apps(ComputerManager* manager, const QString& uuid) const
{
    QVariantList list;
    if (!manager) {
        return list;
    }

    for (NvComputer* computer : manager->getComputers()) {
        QReadLocker lock(&computer->lock);
        if (computer->uuid != uuid) {
            continue;
        }
        for (const NvApp& app : computer->appList) {
            if (!app.hidden) {
                list.append(QVariantMap { { "id", app.id }, { "name", app.name } });
            }
        }
        break;
    }
    return list;
}

QVariantList SplitScreenManager::profiles() const
{
    QVariantList list;
    const QStringList ids = m_Preferences->profileIds();
    const QStringList names = m_Preferences->profileNames();
    for (int i = 0; i < ids.size() && i < names.size(); i++) {
        list.append(QVariantMap { { "id", ids[i] }, { "name", names[i] } });
    }
    return list;
}

void SplitScreenManager::sideSize(StreamingPreferences* preferences, const QString& profileId,
                                  SplitScreen::Layout layout, int& width, int& height)
{
    QVariantMap values = preferences->profileValues(profileId.isEmpty() ? preferences->activeProfileId() : profileId);
    const int profileWidth = values.value("width", preferences->width).toInt();
    const int profileHeight = values.value("height", preferences->height).toInt();
    SplitScreen::sideStreamSize(layout, profileWidth, profileHeight, width, height);
}

QString SplitScreenManager::profileSummary(const QString& profileId, int layout) const
{
    const QVariantMap values = m_Preferences->profileValues(profileId);
    if (values.isEmpty()) {
        return QString();
    }

    int width, height;
    sideSize(m_Preferences, profileId, layout == 1 ? SplitScreen::Layout::Horizontal : SplitScreen::Layout::Vertical,
             width, height);

    QString codec;
    switch (values.value("videocfg").toInt()) {
    case StreamingPreferences::VCC_FORCE_H264: codec = "H.264"; break;
    case StreamingPreferences::VCC_FORCE_HEVC:
    case StreamingPreferences::VCC_FORCE_HEVC_HDR_DEPRECATED: codec = "HEVC"; break;
    case StreamingPreferences::VCC_FORCE_AV1: codec = "AV1"; break;
    case StreamingPreferences::VCC_FORCE_PYROWAVE: codec = "PyroWave"; break;
    default: codec = tr("Automatic codec"); break;
    }

    return tr("%1x%2 · %3 FPS · %4").arg(width).arg(height).arg(values.value("fps").toInt()).arg(codec);
}

QVariantMap SplitScreenManager::profileBitrate(const QString& profileId, int layout) const
{
    const QVariantMap values = m_Preferences->profileValues(profileId);
    if (values.isEmpty()) {
        return QVariantMap();
    }

    int width, height;
    sideSize(m_Preferences, profileId, layout == 1 ? SplitScreen::Layout::Horizontal : SplitScreen::Layout::Vertical,
             width, height);

    const bool automatic = values.value("autoadjustbitrate").toBool();
    const int bitrate = automatic ? StreamingPreferences::getDefaultBitrate(
        width, height, values.value("fps").toInt(), values.value("yuv444").toBool(),
        values.value("videocfg").toInt(), false) : values.value("bitrate").toInt();

    return QVariantMap { { "kbps", bitrate }, { "automatic", automatic } };
}

QString SplitScreenManager::nameOfHost(ComputerManager* manager, const QString& uuid) const
{
    for (NvComputer* computer : manager->getComputers()) {
        QReadLocker lock(&computer->lock);
        if (computer->uuid == uuid) {
            return computer->name;
        }
    }
    return uuid;
}

QString SplitScreenManager::nameOfApp(ComputerManager* manager, const QString& uuid, int appId) const
{
    for (const QVariant& app : apps(manager, uuid)) {
        const QVariantMap map = app.toMap();
        if (map.value("id").toInt() == appId) {
            return map.value("name").toString();
        }
    }
    return QString::number(appId);
}

QString SplitScreenManager::lastHost(int side) const
{
    return QSettings().value(settingKey("host", side)).toString();
}

int SplitScreenManager::lastApp(int side) const
{
    return QSettings().value(settingKey("app", side), 0).toInt();
}

QString SplitScreenManager::lastProfile(int side) const
{
    const QString profile = QSettings().value(settingKey("profile", side)).toString();
    return m_Preferences->profileIds().contains(profile) ? profile : m_Preferences->activeProfileId();
}

void SplitScreenManager::rememberSide(int side, const QString& host, int app, const QString& profile)
{
    if (side < 0 || side >= SplitScreen::kSideCount) {
        return;
    }
    QSettings settings;
    settings.setValue(settingKey("host", side), host);
    settings.setValue(settingKey("app", side), app);
    settings.setValue(settingKey("profile", side), profile);
}

QString SplitScreenManager::validate(const QString& firstHost, int firstApp,
                                     const QString& secondHost, int secondApp) const
{
    if (firstHost.isEmpty() || secondHost.isEmpty()) {
        return tr("Choose a PC for each side.");
    }
    if (firstApp == 0 || secondApp == 0) {
        return tr("Choose an app for each side.");
    }
    if (firstHost == secondHost) {
        return tr("Choose a different PC for each side. A PC streams one session at a time.");
    }
    return QString();
}

QString SplitScreenManager::start(ComputerManager* manager, QObject* qtWindow,
                                  const QString& firstHost, int firstApp, const QString& firstProfile,
                                  const QString& secondHost, int secondApp, const QString& secondProfile)
{
    QString error = validate(firstHost, firstApp, secondHost, secondApp);
    if (!error.isEmpty() || !manager) {
        return error;
    }
    if (Session::get() != nullptr) {
        return tr("A stream is already running.");
    }

    const QString hostIds[2] = { firstHost, secondHost };
    const int appIds[2] = { firstApp, secondApp };
    const QString profileIds[2] = { firstProfile, secondProfile };

    QSettings settings;
    for (int i = 0; i < SplitScreen::kSideCount; i++) {
        settings.setValue(settingKey("host", i), hostIds[i]);
        settings.setValue(settingKey("app", i), appIds[i]);
        settings.setValue(settingKey("profile", i), profileIds[i]);
    }

    // The sides read their profiles from storage: include unsaved edits
    m_Preferences->save();
    settings.sync();

    SplitScreen::SessionConfig config;
    config.layout = (SplitScreen::Layout)m_Layout;
    for (int i = 0; i < SplitScreen::kSideCount; i++) {
        SplitScreen::SideConfig& side = config.sides[i];
        side.hostUuid = hostIds[i];
        side.hostName = nameOfHost(manager, hostIds[i]);
        side.appId = appIds[i];
        side.appName = nameOfApp(manager, hostIds[i], appIds[i]);
        side.profileId = profileIds[i];
        sideSize(m_Preferences, profileIds[i], config.layout, side.streamWidth, side.streamHeight);
    }
    for (const Gamepad& gamepad : m_Gamepads) {
        const int side = m_Sides.value(gamepad.id, -1);
        if (side >= 0) {
            config.sides[side].gamepadPaths.append(gamepad.id);
        }
    }
    config.keyboardMouseSide = m_Sides.value(k_KeyboardMouseId, -1);

    QWindow* window = qobject_cast<QWindow*>(qtWindow);
    QScreen* screen = window && window->screen() ? window->screen() : QGuiApplication::primaryScreen();
    if (screen) {
        config.screenGeometry = screen->geometry();
    }

    SplitScreen::SessionHost host(config);
    return host.run();
}

QString SplitScreenManager::findProfile(StreamingPreferences* preferences, const QString& idOrName)
{
    const QStringList ids = preferences->profileIds();
    const QStringList names = preferences->profileNames();
    if (ids.contains(idOrName)) {
        return idOrName;
    }
    for (int i = 0; i < ids.size() && i < names.size(); i++) {
        if (names[i].compare(idOrName, Qt::CaseInsensitive) == 0) {
            return ids[i];
        }
    }
    return QString();
}

bool SplitScreenManager::configFromCommandLine(const SplitScreenCommandLineParser& parser,
                                               StreamingPreferences* preferences,
                                               SplitScreen::SessionConfig& config, QString& error)
{
    config = SplitScreen::SessionConfig();
    config.layout = (SplitScreen::Layout)parser.layout();
    for (int i = 0; i < SplitScreen::kSideCount; i++) {
        SplitScreen::SideConfig& side = config.sides[i];
        side.hostUuid = parser.getHost(i);
        side.hostName = parser.getHost(i);
        side.appName = parser.getAppName(i);

        if (!parser.getProfile(i).isEmpty()) {
            side.profileId = findProfile(preferences, parser.getProfile(i));
            if (side.profileId.isEmpty()) {
                error = QString("Unknown streaming profile: %1").arg(parser.getProfile(i));
                return false;
            }
        }

        if (parser.width() > 0 && parser.height() > 0) {
            SplitScreen::sideStreamSize(config.layout, parser.width(), parser.height(),
                                        side.streamWidth, side.streamHeight);
        }
        else {
            sideSize(preferences, side.profileId, config.layout, side.streamWidth, side.streamHeight);
        }
    }
    config.keyboardMouseSide = parser.keyboardMouseSide();
    config.streamArguments = parser.streamArguments();
    if (QScreen* screen = QGuiApplication::primaryScreen()) {
        config.screenGeometry = screen->geometry();
    }

#if SDL_VERSION_ATLEAST(2, 24, 0)
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) == 0) {
        MappingManager mappingManager;
        mappingManager.applyMappings();
        int assigned = 0;
        for (int i = 0; i < SDL_NumJoysticks(); i++) {
            const char* path = SDL_IsGameController(i) ? SDL_GameControllerPathForIndex(i) : nullptr;
            if (path && path[0]) {
                config.sides[assigned++ % SplitScreen::kSideCount].gamepadPaths.append(QString::fromUtf8(path));
            }
        }
        SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
        SDL_FlushEvents(SDL_JOYAXISMOTION, SDL_CONTROLLERDEVICEREMAPPED);
    }
#endif
    return true;
}
