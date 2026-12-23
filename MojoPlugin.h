/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <QCheckBox>
#include <QLabel>
#include <QPointer>
#include <QWidget>

#include "OpenRGBPluginInterface.h"
#include "MojoDevice.h"

class MojoPlugin : public QObject, public OpenRGBPluginInterface
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OpenRGBPluginInterface_IID FILE "MojoPlugin.json")
    Q_INTERFACES(OpenRGBPluginInterface)

public:
    ~MojoPlugin() override;

    OpenRGBPluginInfo GetPluginInfo() override;
    unsigned int      GetPluginAPIVersion() override { return OPENRGB_PLUGIN_API_VERSION; }

    void              Load(OpenRGBPluginAPIInterface* plugin_api_ptr) override;
    QWidget*          GetWidget() override;
    QMenu*            GetTrayMenu() override { return nullptr; }
    void              Unload() override;

    void              OnProfileAboutToLoad() override {}
    void              OnProfileLoad(nlohmann::json) override {}
    nlohmann::json    OnProfileSave() override { return {}; }
    unsigned char*    OnSDKCommand(unsigned int, unsigned char*, unsigned int*) override { return nullptr; }
    void              ProfileManagerUpdated(unsigned int) override {}
    void              ResourceManagerUpdated(unsigned int) override {}
    void              SettingsManagerUpdated(unsigned int) override {}

private:
    enum { LIGHTS = 1, CONNECT = 2, RESTORE = 4, WHEEL = 8, DEVICE = 16, ZONE = 32, DISPLAY = 64 };
    enum { ZONE_BODY = 0, ZONE_WHEEL = 1 };

    struct Light
    {
        int      effect = 0;
        uint8_t  level  = 0;
        RGBColor color  = 0;
    };

    OpenRGBPluginAPIInterface* api   = nullptr;
    RGBControllerInterface*    mouse = nullptr;
    std::string                backup_file;
    std::string                status = "Searching for the mouse...";
    QPointer<QLabel>           label;
    std::atomic<bool>          allow_untested{false};

    std::thread                worker;
    std::mutex                 lock;
    std::condition_variable    wake;
    unsigned int               pending = 0;
    bool                       stop    = false;
    std::chrono::steady_clock::time_point due;

    void Request(unsigned int what, int delay_ms);
    void Work();
    void Connect();
    void Write(bool write_wheel);
    nlohmann::json LoadWheel();
    void SaveWheel(bool own);
    void FollowDevice();
    std::string wheel_file;
    std::chrono::steady_clock::time_point zone_event, device_event;
    Light Effective(unsigned int zone);
    void Restore();
    void SendDisplay();
    int       display_mode = 0;
    MojoImage display_image{};
    void SetStatus(const std::string& text);
    std::string last_error;
    RGBController_Setup MakeSetup(const MojoDevice& device, const MojoProfile& data);

    static void ModeChanged(void* self) { ((MojoPlugin*)self)->Request(LIGHTS | WHEEL | DEVICE, 700); }
    static void ZoneModeChanged(void* self, int zone)
    {
        ((MojoPlugin*)self)->Request(ZONE | (zone == ZONE_WHEEL ? LIGHTS | WHEEL : LIGHTS), 700);
    }
};
