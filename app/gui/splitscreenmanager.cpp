#include "splitscreenmanager.h"

#include "backend/computermanager.h"
#include "cli/commandlineparser.h"
#include "settings/mappingmanager.h"
#include "settings/streamingpreferences.h"
#include "streaming/session.h"
#include "streaming/splitscreen/splitsessionhost.h"

#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QWindow>

#include <algorithm>

namespace {

const char* const k_KeyboardMouseId = "keyboard-mouse";
const char* const k_SettingsGroup = "splitscreen";

// Left stick deflection that moves a gamepad, and the repeat delay
constexpr int k_StickThreshold = 24000;
constexpr Uint32 k_StickRepeatMs = 350;

}

SplitScreenManager::SplitScreenManager(StreamingPreferences* preferences, QObject* parent) :
    QObject(parent),
    m_Preferences(preferences)
{
    QSettings settings;
    settings.beginGroup(k_SettingsGroup);
    m_Layout = settings.value("layout", 0).toInt() == 1 ? 1 : 0;
    m_Sides[k_KeyboardMouseId] = qBound(-1, settings.value("keyboardMouseSide", -1).toInt(), 1);

    m_PollTimer.setInterval(16);
    connect(&m_PollTimer, &QTimer::timeout, this, &SplitScreenManager::pollGamepads);
}

SplitScreenManager::~SplitScreenManager()
{
    endAssignment();
}

void SplitScreenManager::setLayout(int layout)
{
    layout = layout == 1 ? 1 : 0;
    if (layout != m_Layout) {
        m_Layout = layout;
        QSettings settings;
        settings.setValue(QString(k_SettingsGroup) + "/layout", m_Layout);
        emit layoutChanged();
    }
}

QVariantList SplitScreenManager::devices() const
{
    QVariantList list;
    list.append(QVariantMap {
        { "id", k_KeyboardMouseId },
        { "name", tr("Keyboard and mouse") },
        { "keyboardMouse", true },
        { "side", m_Sides.value(k_KeyboardMouseId, -1) },
    });
    for (const Device& device : m_Gamepads) {
        list.append(QVariantMap {
            { "id", device.id },
            { "name", device.name },
            { "keyboardMouse", false },
            { "side", m_Sides.value(device.id, -1) },
        });
    }
    return list;
}

QString SplitScreenManager::sideResolution() const
{
    int width, height;
    SplitScreen::sideStreamSize((SplitScreen::Layout)m_Layout, m_Preferences->width, m_Preferences->height, width, height);
    return QString("%1x%2").arg(width).arg(height);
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
            { "uuid", computer->uuid },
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
    QSettings settings;
    return settings.value(QString("%1/host%2").arg(k_SettingsGroup).arg(side)).toString();
}

int SplitScreenManager::lastApp(int side) const
{
    QSettings settings;
    return settings.value(QString("%1/app%2").arg(k_SettingsGroup).arg(side), 0).toInt();
}

void SplitScreenManager::openGamepad(int deviceIndex)
{
    if (!SDL_IsGameController(deviceIndex)) {
        return;
    }

    const SDL_JoystickID instanceId = SDL_JoystickGetDeviceInstanceID(deviceIndex);
    for (const Device& device : m_Gamepads) {
        if (device.instanceId == instanceId) {
            return;
        }
    }

    // Children identify their gamepads by the same SDL device path
    const char* path = SDL_GameControllerPathForIndex(deviceIndex);
    if (path == nullptr || path[0] == 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Split screen: gamepad %d has no device path and cannot be assigned", deviceIndex);
        return;
    }

    SDL_GameController* controller = SDL_GameControllerOpen(deviceIndex);
    if (!controller) {
        return;
    }

    // Replace a stale entry for the same device (reconnected)
    for (int i = 0; i < m_Gamepads.size(); i++) {
        if (m_Gamepads[i].id == path) {
            if (m_Gamepads[i].controller) {
                SDL_GameControllerClose(m_Gamepads[i].controller);
            }
            m_Gamepads.removeAt(i);
            break;
        }
    }

    Device device;
    device.id = QString::fromUtf8(path);
    const char* name = SDL_GameControllerName(controller);
    device.name = name ? QString::fromUtf8(name) : tr("Gamepad");
    device.instanceId = instanceId;
    device.controller = controller;
    m_Gamepads.append(device);
}

void SplitScreenManager::closeGamepads()
{
    for (Device& device : m_Gamepads) {
        if (device.controller) {
            SDL_GameControllerClose(device.controller);
            device.controller = nullptr;
            device.instanceId = -1;
        }
    }
}

void SplitScreenManager::beginAssignment()
{
    if (m_Assigning) {
        return;
    }
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) failed: %s", SDL_GetError());
        return;
    }
    m_Assigning = true;

    MappingManager mappingManager;
    mappingManager.applyMappings();

    SDL_PumpEvents();
    SDL_FlushEvents(SDL_JOYAXISMOTION, SDL_CONTROLLERDEVICEREMAPPED);

    // Only gamepads attached now (or later, while assigning) are listed
    m_Gamepads.clear();
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        openGamepad(i);
    }
    m_LastAxisMove.clear();
    m_PollTimer.start();
    emit devicesChanged();
}

void SplitScreenManager::endAssignment()
{
    if (!m_Assigning) {
        return;
    }
    m_Assigning = false;
    m_PollTimer.stop();
    closeGamepads();
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
    SDL_FlushEvents(SDL_JOYAXISMOTION, SDL_CONTROLLERDEVICEREMAPPED);
}

void SplitScreenManager::move(const QString& id, int direction)
{
    int side = m_Sides.value(id, -1);
    if (direction < 0) {
        side = side == 1 ? -1 : 0;
    }
    else if (direction > 0) {
        side = side == 0 ? -1 : 1;
    }
    else {
        return;
    }

    m_Sides[id] = side;
    if (id == k_KeyboardMouseId) {
        QSettings settings;
        settings.setValue(QString(k_SettingsGroup) + "/keyboardMouseSide", side);
    }
    emit devicesChanged();
}

void SplitScreenManager::moveDevice(const QString& id, int direction)
{
    move(id, direction);
}

bool SplitScreenManager::hasAssignedInput() const
{
    if (m_Sides.value(k_KeyboardMouseId, -1) >= 0) {
        return true;
    }
    for (const Device& device : m_Gamepads) {
        if (m_Sides.value(device.id, -1) >= 0) {
            return true;
        }
    }
    return false;
}

void SplitScreenManager::pollGamepads()
{
    SDL_PumpEvents();

    bool changed = false;
    SDL_Event event;
    while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERDEVICEREMAPPED) > 0) {
        switch (event.type) {
        case SDL_CONTROLLERDEVICEADDED:
            openGamepad(event.cdevice.which);
            changed = true;
            break;

        case SDL_CONTROLLERDEVICEREMOVED:
            for (int i = 0; i < m_Gamepads.size(); i++) {
                if (m_Gamepads[i].instanceId == event.cdevice.which) {
                    SDL_GameControllerClose(m_Gamepads[i].controller);
                    m_Gamepads.removeAt(i);
                    changed = true;
                    break;
                }
            }
            break;

        case SDL_CONTROLLERBUTTONDOWN: {
            const Device* device = nullptr;
            for (const Device& candidate : m_Gamepads) {
                if (candidate.instanceId == event.cbutton.which) {
                    device = &candidate;
                    break;
                }
            }
            if (!device) {
                break;
            }
            const QString id = device->id;
            switch (event.cbutton.button) {
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
                if (m_Layout == 0) move(id, -1);
                break;
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                if (m_Layout == 0) move(id, 1);
                break;
            case SDL_CONTROLLER_BUTTON_DPAD_UP:
                if (m_Layout == 1) move(id, -1);
                break;
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                if (m_Layout == 1) move(id, 1);
                break;
            case SDL_CONTROLLER_BUTTON_A:
                emit gamepadAccept();
                break;
            case SDL_CONTROLLER_BUTTON_B:
                emit gamepadBack();
                break;
            }
            break;
        }

        case SDL_CONTROLLERAXISMOTION: {
            const Uint8 axis = m_Layout == 0 ? SDL_CONTROLLER_AXIS_LEFTX : SDL_CONTROLLER_AXIS_LEFTY;
            if (event.caxis.axis != axis || std::abs((int)event.caxis.value) < k_StickThreshold) {
                break;
            }
            const Uint32 now = SDL_GetTicks();
            if (m_LastAxisMove.contains(event.caxis.which) &&
                    now - m_LastAxisMove.value(event.caxis.which) < k_StickRepeatMs) {
                break;
            }
            for (const Device& device : m_Gamepads) {
                if (device.instanceId == event.caxis.which) {
                    m_LastAxisMove[event.caxis.which] = now;
                    move(device.id, event.caxis.value < 0 ? -1 : 1);
                    break;
                }
            }
            break;
        }
        }
    }

    // Raw joystick events are not used here; don't let them pile up
    SDL_FlushEvents(SDL_JOYAXISMOTION, SDL_JOYDEVICEREMOVED);
#if SDL_VERSION_ATLEAST(2, 24, 0)
    SDL_FlushEvent(SDL_JOYBATTERYUPDATED);
#endif

    if (changed) {
        emit devicesChanged();
    }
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
                                  const QString& firstHost, int firstApp,
                                  const QString& secondHost, int secondApp)
{
    QString error = validate(firstHost, firstApp, secondHost, secondApp);
    if (!error.isEmpty() || !manager) {
        return error;
    }
    if (Session::get() != nullptr) {
        return tr("A stream is already running.");
    }

    endAssignment();

    QSettings settings;
    settings.beginGroup(k_SettingsGroup);
    settings.setValue("host0", firstHost);
    settings.setValue("app0", firstApp);
    settings.setValue("host1", secondHost);
    settings.setValue("app1", secondApp);
    settings.endGroup();

    SplitScreen::SessionConfig config;
    config.layout = (SplitScreen::Layout)m_Layout;
    const QString hostIds[2] = { firstHost, secondHost };
    const int appIds[2] = { firstApp, secondApp };
    for (int i = 0; i < SplitScreen::kSideCount; i++) {
        config.sides[i].hostUuid = hostIds[i];
        config.sides[i].hostName = nameOfHost(manager, hostIds[i]);
        config.sides[i].appId = appIds[i];
        config.sides[i].appName = nameOfApp(manager, hostIds[i], appIds[i]);
    }
    for (const Device& device : m_Gamepads) {
        const int side = m_Sides.value(device.id, -1);
        if (side >= 0) {
            config.sides[side].gamepadPaths.append(device.id);
        }
    }
    config.keyboardMouseSide = m_Sides.value(k_KeyboardMouseId, -1);
    SplitScreen::sideStreamSize(config.layout, m_Preferences->width, m_Preferences->height,
                                config.streamWidth, config.streamHeight);

    QWindow* window = qobject_cast<QWindow*>(qtWindow);
    QScreen* screen = window && window->screen() ? window->screen() : QGuiApplication::primaryScreen();
    if (screen) {
        config.screenGeometry = screen->geometry();
    }

    SplitScreen::SessionHost host(config);
    return host.run();
}

SplitScreen::SessionConfig SplitScreenManager::configFromCommandLine(const SplitScreenCommandLineParser& parser,
                                                                    StreamingPreferences* preferences)
{
    SplitScreen::SessionConfig config;
    config.layout = (SplitScreen::Layout)parser.layout();
    for (int i = 0; i < SplitScreen::kSideCount; i++) {
        config.sides[i].hostUuid = parser.getHost(i);
        config.sides[i].hostName = parser.getHost(i);
        config.sides[i].appName = parser.getAppName(i);
    }
    config.keyboardMouseSide = parser.keyboardMouseSide();
    config.streamArguments = parser.streamArguments();
    SplitScreen::sideStreamSize(config.layout,
                                parser.width() > 0 ? parser.width() : preferences->width,
                                parser.height() > 0 ? parser.height() : preferences->height,
                                config.streamWidth, config.streamHeight);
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
    return config;
}
