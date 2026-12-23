/* SPDX-License-Identifier: GPL-2.0-or-later                                   */
/* USB protocol of the MOJO MJ-189, based on mkerkstra/mojo-mouse-macos (MIT). */
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

struct MojoError : std::runtime_error { using std::runtime_error::runtime_error; };

typedef std::array<uint8_t, 128> MojoProfile;
typedef std::array<uint8_t, 6>   MojoBody;      /* effect, level, option, R, G, B */
typedef std::array<uint8_t, 24>  MojoWheel;     /* one RGB color per DPI stage    */

typedef std::array<uint8_t, 512> MojoImage;     /* side display, 96 x 39 pixels    */

enum
{
    MOJO_DISPLAY_LOGO     = 0,
    MOJO_DISPLAY_SENSOR   = 1,
    MOJO_DISPLAY_DPI      = 2,
    MOJO_DISPLAY_FIRMWARE = 3,
    MOJO_DISPLAY_POLLING  = 4,
    MOJO_DISPLAY_CUSTOM   = 5
};

constexpr int MOJO_BODY_OFFSET  = 73;
constexpr int MOJO_WHEEL_OFFSET = 100;
#define MOJO_TESTED_VERSION "0316"

class MojoDevice
{
public:
    MojoDevice();
    ~MojoDevice();
    MojoDevice(const MojoDevice&) = delete;
    MojoDevice& operator=(const MojoDevice&) = delete;

    std::string path;
    std::string version;

    uint8_t     ActiveProfile();
    MojoProfile ReadProfile(uint8_t number);

    /* Changes lighting bytes only, verifies them and rolls back on failure. */
    /* Returns true if anything was written.                                 */
    bool        SetLights(const std::optional<MojoBody>& body, const std::optional<MojoWheel>& wheel,
                          const std::string& backup_file);
    /* The mouse offers no way to read the display content back. */
    void        SetDisplay(int mode, const MojoImage& image);
    void        Restore(const std::string& backup_file);

private:
    int  fd = -1;
    uint8_t     ActiveProfileOnce();
    MojoProfile ReadProfileOnce(uint8_t number);
    void Command(uint8_t opcode, uint8_t a = 0, uint8_t b = 0);
    std::array<uint8_t, 8> Reply(uint8_t opcode);
    void SendPackets(const uint8_t* data);
    void SendProfile(uint8_t number, const MojoProfile& data);
};
