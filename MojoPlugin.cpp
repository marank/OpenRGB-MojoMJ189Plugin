/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "MojoPlugin.h"

#include <fstream>

#include "DisplayEditor.h"

#include <QPushButton>
#include <QTime>
#include <QVBoxLayout>

static const char* SETTINGS_KEY = "MojoMJ189Plugin";

/* No direct mode on purpose: the mouse stores every change permanently, */
/* so software effects would constantly write to its memory.             */
static mode MakeMode(const char* name, int value, unsigned int slider, unsigned int from, unsigned int to,
                     unsigned int initial, bool color)
{
    mode m;
    m.name       = name;
    m.value      = value;
    m.flags      = MODE_FLAG_AUTOMATIC_SAVE | slider;
    m.color_mode = MODE_COLORS_NONE;
    if(slider == MODE_FLAG_HAS_BRIGHTNESS)
    {
        m.brightness_min = from; m.brightness_max = to; m.brightness = initial;
    }
    if(slider == MODE_FLAG_HAS_SPEED)
    {
        m.speed_min = from; m.speed_max = to; m.speed = initial;
    }
    if(color)
    {
        m.flags     |= MODE_FLAG_HAS_MODE_SPECIFIC_COLOR;
        m.color_mode = MODE_COLORS_MODE_SPECIFIC;
        m.colors_min = m.colors_max = 1;
        m.colors.resize(1);
    }
    return m;
}

MojoPlugin::~MojoPlugin()
{
    Unload();
}

OpenRGBPluginInfo MojoPlugin::GetPluginInfo()
{
    OpenRGBPluginInfo info;
    info.Name            = "MOJO MJ-189";
    info.Description     = "Lighting control for the MOJO MJ-189 mouse";
    info.Version         = "1.0";
    info.Commit          = "";
    info.URL             = "";
    info.Location        = OPENRGB_PLUGIN_LOCATION_SETTINGS;
    info.Label           = "MOJO MJ-189";
    info.ProtocolVersion = 0;
    return info;
}

void MojoPlugin::Load(OpenRGBPluginAPIInterface* plugin_api_ptr)
{
    api         = plugin_api_ptr;
    backup_file = (api->GetConfigurationDirectory() / "mojo-mj189-original.txt").string();
    wheel_file  = (api->GetConfigurationDirectory() / "mojo-mj189-wheel.json").string();
    nlohmann::json settings = api->GetSettings(SETTINGS_KEY);
    if(settings.contains("allow_untested") && settings["allow_untested"].is_boolean())
        allow_untested = settings["allow_untested"].get<bool>();
    stop    = false;
    pending = 0;
    worker  = std::thread(&MojoPlugin::Work, this);
    Request(CONNECT, 0);
}

void MojoPlugin::Unload()
{
    if(worker.joinable())
    {
        {
            std::lock_guard<std::mutex> guard(lock);
            stop = true;
        }
        wake.notify_all();
        worker.join();
    }
    if(mouse)
    {
        /* Not deleted: the OpenRGB 1.1 device page still uses the controller */
        /* while closing. Only the callbacks into this plugin are removed.    */
        RGBController_Setup empty{};
        empty.name = mouse->GetName();
        empty.type = DEVICE_TYPE_MOUSE;
        empty.modes.push_back(MakeMode("Off", 0, 0, 0, 0, 0, false));
        api->UnregisterVirtualRGBController(mouse);
        api->UpdateVirtualRGBController(mouse, &empty);
        mouse = nullptr;
    }
}

QWidget* MojoPlugin::GetWidget()
{
    QWidget*     widget  = new QWidget();
    QVBoxLayout* layout  = new QVBoxLayout(widget);
    label                = new QLabel();
    label->setWordWrap(true);
    {
        std::lock_guard<std::mutex> guard(lock);
        label->setText(QString::fromStdString(status));
    }
    QLabel* help = new QLabel(
        "Set colors and effects on the Devices tab. The mouse has two zones, Body and Scroll Wheel. "
        "Changes are stored in the mouse after a short delay.");
    help->setWordWrap(true);
    QPushButton* search  = new QPushButton("Search again");
    QPushButton* restore = new QPushButton("Restore original lighting");
    QCheckBox*   allow   = new QCheckBox("Allow writing to untested device versions (at your own risk)");
    allow->setChecked(allow_untested);

    layout->addWidget(label);
    layout->addWidget(help);
    layout->addWidget(search, 0, Qt::AlignLeft);
    layout->addWidget(restore, 0, Qt::AlignLeft);
    layout->addWidget(allow);
    layout->addWidget(new DisplayEditor([this](int mode, const MojoImage& image)
    {
        {
            std::lock_guard<std::mutex> guard(lock);
            display_mode  = mode;
            display_image = image;
        }
        Request(DISPLAY, 0);
    }));
    layout->addStretch();

    connect(search,  &QPushButton::clicked, this, [this] { Request(CONNECT, 0); });
    connect(restore, &QPushButton::clicked, this, [this] { Request(RESTORE, 0); });
    connect(allow,   &QCheckBox::toggled,   this, [this](bool on)
    {
        allow_untested = on;
        nlohmann::json settings;
        settings["allow_untested"] = on;
        api->SetSettings(SETTINGS_KEY, settings);
        api->SaveSettings();
    });
    return widget;
}

/* Separate file because SetSettings() resets the zone selection in the UI. */
nlohmann::json MojoPlugin::LoadWheel()
{
    std::ifstream  in(wheel_file);
    nlohmann::json data = in ? nlohmann::json::parse(in, nullptr, false) : nlohmann::json::object();
    return data.is_object() ? data : nlohmann::json::object();
}

void MojoPlugin::SaveWheel(bool own)
{
    nlohmann::json data;
    data["wheel_own"]        = own;
    data["wheel_color"]      = mouse->GetZoneModeColor(ZONE_WHEEL, 0, 0);
    data["wheel_brightness"] = mouse->GetZoneModeBrightness(ZONE_WHEEL, 0);
    std::ofstream(wheel_file, std::ios::trunc) << data.dump(4) << '\n';
}

/* A change to the entire device overrides the modes of the zones. */
void MojoPlugin::FollowDevice()
{
    for(unsigned int zone : { ZONE_BODY, ZONE_WHEEL })
        if(mouse && mouse->GetZoneActiveMode(zone) >= 0) mouse->SetZoneActiveMode(zone, -1);
}

void MojoPlugin::SetStatus(const std::string& text)
{
    {
        std::lock_guard<std::mutex> guard(lock);
        status = text;
    }
    QMetaObject::invokeMethod(this, [this, text]
    {
        if(label) label->setText(QString::fromStdString(text));
    }, Qt::QueuedConnection);
}

void MojoPlugin::Request(unsigned int what, int delay_ms)
{
    /* Triggered by FollowDevice() */
    if(std::this_thread::get_id() == worker.get_id()) return;
    {
        std::lock_guard<std::mutex> guard(lock);
        pending |= what;
        const auto now = std::chrono::steady_clock::now();
        if(what & DEVICE) device_event = now;
        if(what & ZONE)   zone_event   = now;
        due = now + std::chrono::milliseconds(delay_ms);
    }
    wake.notify_all();
}

void MojoPlugin::Work()
{
    std::unique_lock<std::mutex> guard(lock);
    while(true)
    {
        wake.wait(guard, [this] { return stop || pending; });
        /* Collect rapid changes into one write. */
        while(!stop && std::chrono::steady_clock::now() < due) wake.wait_until(guard, due);
        const unsigned int what = pending;
        const bool         last = stop;
        /* Loading a profile updates zones and device together; keep the zones then. */
        const bool whole_device = (what & DEVICE) && device_event > zone_event + std::chrono::milliseconds(200);
        pending = 0;
        guard.unlock();
        try
        {
            if(whole_device && !(what & RESTORE))    FollowDevice();
            if((what & LIGHTS) && !(what & RESTORE)) Write(what & WHEEL);
            if(what & RESTORE)                       Restore();
            if((what & CONNECT) && !last)            Connect();
            if(what & DISPLAY)                       SendDisplay();
        }
        catch(const std::exception& e)
        {
            last_error = e.what();
            SetStatus("Error: " + last_error);
        }
        if(last) return;
        guard.lock();
    }
}

static std::vector<mode> BodyModes()
{
    return
    {
        MakeMode("Static",    1, MODE_FLAG_HAS_BRIGHTNESS, 2, 10, 10, true),
        MakeMode("Breathing", 2, MODE_FLAG_HAS_SPEED,      2, 10, 5,  true),
        MakeMode("Rainbow",   3, MODE_FLAG_HAS_SPEED,      6, 30, 15, false),
        MakeMode("Reactive",  4, MODE_FLAG_HAS_SPEED,      2, 10, 10, true),
        MakeMode("Off",       0, 0,                        0, 0,  0,  false),
    };
}

static std::vector<mode> WheelModes()
{
    return { MakeMode("Static", 1, MODE_FLAG_HAS_BRIGHTNESS, 1, 100, 100, true), MakeMode("Off", 0, 0, 0, 0, 0, false) };
}

/* The wheel has no brightness setting, so its color is scaled instead. */
static RGBColor Dim(RGBColor c, unsigned int percent)
{
    percent = std::min(percent, 100u);
    const unsigned int r = (RGBGetRValue(c) * percent + 50) / 100;
    const unsigned int g = (RGBGetGValue(c) * percent + 50) / 100;
    const unsigned int b = (RGBGetBValue(c) * percent + 50) / 100;
    return ToRGBColor(r, g, b);
}

RGBController_Setup MojoPlugin::MakeSetup(const MojoDevice& device, const MojoProfile& data)
{
    RGBController_Setup s{};
    s.name                 = "MOJO MJ-189";
    s.description          = "MOJO MJ-189 Silent Gaming Mouse";
    s.vendor               = "MOJO";
    s.version              = device.version;
    s.location             = "HID: " + device.path;
    s.type                 = DEVICE_TYPE_MOUSE;
    s.object_ptr           = this;
    s.DeviceUpdateMode     = ModeChanged;
    s.DeviceUpdateZoneMode = ZoneModeChanged;

    s.zones.resize(2);
    s.leds.resize(2);
    s.zones[ZONE_BODY].name   = s.leds[ZONE_BODY].name   = "Body";
    s.zones[ZONE_WHEEL].name  = s.leds[ZONE_WHEEL].name  = "Scroll Wheel";
    s.zones[ZONE_BODY].modes  = BodyModes();
    s.zones[ZONE_WHEEL].modes = WheelModes();
    for(zone& z : s.zones)
    {
        z.type     = ZONE_TYPE_SINGLE;
        z.leds_min = z.leds_max = z.leds_count = 1;
    }

    const uint8_t* p = data.data() + MOJO_BODY_OFFSET;
    s.modes = BodyModes();
    for(size_t i = 0; i < s.modes.size(); i++)
    {
        mode& m = s.modes[i];
        if(!m.colors.empty()) m.colors[0] = ToRGBColor(p[3], p[4], p[5]);
        if(m.value != p[0]) continue;
        s.active_mode = (int)i;
        if(m.speed_max)      m.speed      = std::min(std::max<unsigned int>(p[1], m.speed_min),      m.speed_max);
        if(m.brightness_max) m.brightness = std::min(std::max<unsigned int>(p[1], m.brightness_min), m.brightness_max);
    }
    s.zones[ZONE_BODY].modes       = s.modes;
    s.zones[ZONE_BODY].active_mode = -1;

    p = data.data() + MOJO_WHEEL_OFFSET;
    const bool     off    = std::all_of(p, p + 24, [](uint8_t v) { return v == 0; });
    const RGBColor actual = ToRGBColor(p[0], p[1], p[2]);
    zone&          wheel  = s.zones[ZONE_WHEEL];
    wheel.modes[0].colors[0] = off ? ToRGBColor(255, 255, 255) : actual;
    wheel.active_mode        = -1;

    const nlohmann::json saved = LoadWheel();
    /* Use the saved values only if they match the mouse. */
    const RGBColor     color   = saved.value("wheel_color", 0u);
    const unsigned int percent = saved.value("wheel_brightness", 0u);
    if(percent >= 1 && percent <= 100 && (off || Dim(color, percent) == actual))
    {
        wheel.modes[0].colors[0]  = color;
        wheel.modes[0].brightness = percent;
    }
    if(saved.value("wheel_own", false)) wheel.active_mode = off ? 1 : 0;
    return s;
}

void MojoPlugin::Connect()
{
    MojoDevice  device;
    MojoProfile data = device.ReadProfile(device.ActiveProfile());
    RGBController_Setup setup = MakeSetup(device, data);

    if(!mouse)
    {
        mouse = api->CreateVirtualRGBController(&setup);
        api->RegisterVirtualRGBController(mouse);
    }
    else
    {
        api->UpdateVirtualRGBController(mouse, &setup);
    }
    SetStatus("Mouse connected (" + device.path + ", version " + device.version + ")." +
              (device.version == MOJO_TESTED_VERSION ? "" :
               " This version is untested (known: " MOJO_TESTED_VERSION "), writing is disabled by default."));
}

MojoPlugin::Light MojoPlugin::Effective(unsigned int zone)
{
    Light     light;
    const int own    = mouse->GetZoneActiveMode(zone);
    const int common = mouse->GetActiveMode();

    if(own >= 0)
    {
        const unsigned int m     = (unsigned int)own;
        const unsigned int flags = mouse->GetZoneModeFlags(zone, m);
        light.effect = (zone == ZONE_BODY ? BodyModes() : WheelModes()).at(m).value;
        if(flags & MODE_FLAG_HAS_BRIGHTNESS) light.level = (uint8_t)mouse->GetZoneModeBrightness(zone, m);
        if(flags & MODE_FLAG_HAS_SPEED)      light.level = (uint8_t)mouse->GetZoneModeSpeed(zone, m);
        if(mouse->GetZoneModeColorsCount(zone, m)) light.color = mouse->GetZoneModeColor(zone, m, 0);
        if(zone == ZONE_WHEEL)               light.color = Dim(light.color, light.level);
    }
    else
    {
        const unsigned int m     = (unsigned int)common;
        const unsigned int flags = mouse->GetModeFlags(m);
        light.effect = BodyModes().at(m).value;
        if(flags & MODE_FLAG_HAS_BRIGHTNESS) light.level = (uint8_t)mouse->GetModeBrightness(m);
        if(flags & MODE_FLAG_HAS_SPEED)      light.level = (uint8_t)mouse->GetModeSpeed(m);
        if(mouse->GetModeColorsCount(m))     light.color = mouse->GetModeColor(m, 0);
        /* Apply the device brightness (2-10) to the wheel as well. */
        if(zone == ZONE_WHEEL)               light.color = Dim(light.color, mouse->GetModeBrightness(0) * 10);
    }
    return light;
}

void MojoPlugin::Write(bool write_wheel)
{
    if(!mouse) return;

    const Light body  = Effective(ZONE_BODY);
    const Light wheel = Effective(ZONE_WHEEL);
    const MojoBody b  = { (uint8_t)body.effect, body.level, 0, (uint8_t)RGBGetRValue(body.color),
                          (uint8_t)RGBGetGValue(body.color), (uint8_t)RGBGetBValue(body.color) };

    /* Leave the wheel alone unless it changed, to keep its colors per DPI stage. */
    /* It does not support the rainbow effect.                                    */
    std::optional<MojoWheel> w;
    if(write_wheel && wheel.effect != 3)
    {
        w.emplace();
        for(int i = 0; i < 24; i += 3)
        {
            (*w)[i]     = RGBGetRValue(wheel.color);
            (*w)[i + 1] = RGBGetGValue(wheel.color);
            (*w)[i + 2] = RGBGetBValue(wheel.color);
        }
    }

    int attempt = 1;
    for(; ; attempt++)
    {
        MojoDevice device;
        if(device.version != MOJO_TESTED_VERSION && !allow_untested)
            throw MojoError("Device version " + device.version + " is untested (known: " MOJO_TESTED_VERSION
                            "), nothing was changed.");
        try
        {
            device.SetLights(b, w, backup_file);
            break;
        }
        catch(const MojoError& e)
        {
            last_error = e.what();
            if(attempt >= 3) throw;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    if(write_wheel)
    {
        SaveWheel(mouse->GetZoneActiveMode(ZONE_WHEEL) >= 0);
    }
    std::string text = "Saved and confirmed by the mouse at " + QTime::currentTime().toString("HH:mm:ss").toStdString() +
                       ".";
    if(attempt > 1)         text += " This took " + std::to_string(attempt) + " attempts.";
    if(!last_error.empty()) text += "\nLast error since startup: " + last_error;
    SetStatus(text);
}

void MojoPlugin::Restore()
{
    {
        MojoDevice device;
        if(device.version != MOJO_TESTED_VERSION && !allow_untested)
            throw MojoError("Device version is untested, nothing was changed.");
        device.Restore(backup_file);
        if(mouse) SaveWheel(true);
    }
    Connect();
    SetStatus("Original lighting restored.");
}

void MojoPlugin::SendDisplay()
{
    int       mode;
    MojoImage image;
    {
        std::lock_guard<std::mutex> guard(lock);
        mode  = display_mode;
        image = display_image;
    }
    for(int attempt = 1; ; attempt++)
    {
        MojoDevice device;
        if(device.version != MOJO_TESTED_VERSION && !allow_untested)
            throw MojoError("Device version is untested, nothing was changed.");
        try
        {
            device.SetDisplay(mode, image);
            break;
        }
        catch(const MojoError&)
        {
            if(attempt >= 3) throw;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    SetStatus("Sent to the side display. The mouse cannot confirm what it shows.");
}
