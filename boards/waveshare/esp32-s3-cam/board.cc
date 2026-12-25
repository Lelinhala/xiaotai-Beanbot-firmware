// SPDX-License-Identifier: MIT
#include "xiaotai/board.hpp"
#include "xiaotai/parts/audio.h"
#include "xiaotai/parts/button.h"
#include "xiaotai/parts/camera_dvp.h"
#include "xiaotai/port/log.h"
#include "xiaotai_board_data.hpp"
#include "peripherals.hpp"
#include "pca_console.hpp"

#include "esp_heap_caps.h"
#include "bus_release.hpp"

namespace {
static void CameraTrace(const char* phase)
{
    // The initial power_off runs before the Wi-Fi driver is initialized.
    // This callback must not touch the network stack, including during teardown.
    XIAOTAI_LOGI("ws-cam","camera=%s xclk=10MHz internal=%u largest=%u",
        phase,unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)),
        unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)));
}
constexpr xiaotai_i2c_config_t kBus{0, 8, 7, 400000, true, 100};
constexpr xiaotai_gpio_config_t kBoot{0, true, true, false, false, false};
constexpr xiaotai_gpio_config_t kPower{15, true, true, false, false, false};
constexpr xiaotai_network_t kWifi{
    {XIAOTAI_NETWORK_WIFI, XIAOTAI_PROVISION_PORTAL | XIAOTAI_PROVISION_SERIAL},
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
};

class WaveshareCam final : public xiaotai::board::Board {
public:
    xiaotai_err_t Init() override
    {
        auto err = xiaotai_i2c_create(&kBus, &bus_);
        if (err != XIAOTAI_OK) return err;
        if ((err=xiaotai_mutex_init(&ws_cam::displayGate))!=XIAOTAI_OK) return err;
        ws_cam::displayGateReady=true;
        const auto pwm = ws_cam::drive.Init(bus_);
        const int range = ws_cam::tof.Init(bus_);
        ws_cam::StartRobot();
        const int cmd = xiaotai_at_local_register("AT+TOF", nullptr, ws_cam::RangeCommand);
        XIAOTAI_LOGI("ws-cam", "VL6180X 0x29 init=%d console=%d", range, cmd);
        const auto console = xiaotai_at_local_register("AT+PCA", "[STOP|L F|L B|R F|R B|SERVO 0..70]", ws_cam::Control);
        XIAOTAI_LOGI("ws-cam", "PCA9685 0x41 init=%d console=%d", int(pwm), int(console));
        if ((err = expander_.Init(bus_)) != XIAOTAI_OK) {
            XIAOTAI_LOGE("ws-cam", "CH32V003 0x24 init failed: %d", int(err));
            return err;
        }
        XIAOTAI_LOGI("ws-cam", "SDA=8 SCL=7; SH1106=0x3c; OV2640=0x30 on demand");
        for (uint8_t addr : kAddresses) {
            if ((err = xiaotai_i2c_probe(bus_, addr)) != XIAOTAI_OK) {
                XIAOTAI_LOGE("ws-cam", "missing I2C device 0x%02x: %d", unsigned(addr), int(err));
                return err;
            }
        }

        xiaotai_line_t boot{};
        if ((err = xiaotai_line_gpio_input(&kBoot, &boot)) != XIAOTAI_OK ||
            (err = xiaotai_line_gpio_input(&kPower, &power_)) != XIAOTAI_OK) return err;
        const xiaotai_button_config_t button{boot, "main", 50, false, 0};
        if ((err = xiaotai_button_create(&button, &boot_)) != XIAOTAI_OK) return err;
        key_.desc = boot_->desc;
        key_.self = this;
        key_.open = [](void* ctx) {
            auto* b = static_cast<WaveshareCam*>(ctx);
            return b->boot_->open(b->boot_->self);
        };
        key_.poll = [](void* ctx) {
            auto* b = static_cast<WaveshareCam*>(ctx);
            b->PollPower();
            return b->boot_->poll(b->boot_->self);
        };

        if ((err = CreateAudio()) != XIAOTAI_OK) return err;
        xiaotai_display_config_t display{};
        display.desc.width = 128;
        display.desc.height = 64;
        display.desc.pixel = XIAOTAI_PIXEL_MONO1_VLSB;
        display.desc.render = XIAOTAI_RENDER_FULL;
        display.panel = oled_.Panel(bus_);
        if ((err = xiaotai_display_create(&display, &display_)) != XIAOTAI_OK) return err;

        xiaotai_camera_dvp_config_t camera{};
        camera.sccb = bus_;
        camera.xclk_pin = 38;
        camera.xclk_hz = 10000000;
        camera.xclk_timer = camera.xclk_channel = 1;
        constexpr int data[] = {45, 47, 48, 46, 42, 40, 39, 21};
        for (size_t i = 0; i < 8; ++i) camera.data_pins[i] = data[i];
        camera.vsync_pin = 17;
        camera.href_pin = 18;
        camera.pclk_pin = 41;
        camera.sensor_id = 0x0026;
        camera.max_width = 320;
        camera.max_height = 240;
        camera.rotation = 0;
        camera.power = {[](void* ctx,bool on) -> xiaotai_err_t {
            auto pin=static_cast<ws_cam::Expander*>(ctx)->Camera();
            auto result=xiaotai_line_set(&pin,on);
            CameraTrace(on?"power_on":"power_off");
            return result;
        },nullptr,&expander_};
        camera.power_settle_ms = 20;
        return xiaotai_camera_dvp_create(&camera, &camera_);
    }

    xiaotai_board_identity_t Identity() const override
    {
        return {XIAOTAI_BOARD_MODEL, XIAOTAI_BOARD_REVISION,
                XIAOTAI_BOARD_PROFILE_MODEL, XIAOTAI_BOARD_PROFILE_CHIP};
    }
    const xiaotai_audio_input_t* AudioInput(size_t i) override { return i ? nullptr : mic_; }
    const xiaotai_audio_output_t* AudioOutput(size_t i) override { return i ? nullptr : speaker_; }
    const xiaotai_display_t* Display(size_t i) override { return i ? nullptr : display_; }
    const xiaotai_input_t* Input(size_t i) override { return i ? nullptr : &key_; }
    const xiaotai_camera_t* Camera(size_t i) override { return i ? nullptr : camera_; }
    const xiaotai_network_t* Network(size_t i) override { return i ? nullptr : &kWifi; }
    void Report(xiaotai_hal_write_fn_t write, void* ctx) override
    {
        write(ctx, "WS S3-CAM SH1106 128x64 OV2640 QVGA BOOT=0 PWR=15");
        xiaotai_audio_device_report(mic_, write, ctx);
    }

private:
    void PollPower()
    {
        bool held = false;
        if (xiaotai_line_get(&power_, &held) != XIAOTAI_OK) {
            power_since_ = 0;
            return;
        }
        if (!held) { armed_ = true; power_since_ = 0; return; }
        if (!armed_) return; // Require release after power-up and between attempts.
        const auto now = xiaotai_time_us();
        if (!power_since_) power_since_ = now;
        if (now - power_since_ < 3000000) return;
        armed_ = false;
        if (expander_.DropBattery() != XIAOTAI_OK)
            XIAOTAI_LOGE("ws-cam", "BAT_EN write failed");
    }

    xiaotai_err_t CreateAudio()
    {
        const xiaotai_es7210_config_t adc{bus_, 0x40, 256, 0x0f};
        xiaotai_es8311_config_t dac{};
        dac.bus = bus_;
        dac.address = 0x18;
        dac.mclk_multiple = 256;
        dac.playback = true;
        dac.i2c_hz = kBus.hz;
        xiaotai_audio_device_config_t audio{};
        auto err = xiaotai_es7210_create(&adc, &audio.capture_codec);
        if (err != XIAOTAI_OK) return err;
        if ((err = xiaotai_es8311_create(&dac, &audio.playback_codec)) != XIAOTAI_OK) return err;
        audio.i2s = {0, 10, 11, 12, 13, 14, 16000, 256, 4, 2, 0, 0,
                     XIAOTAI_I2S_SLOTS, XIAOTAI_I2S_SLOTS};
        audio.group = 1;
        audio.capture_channels = 4;
        // ES7210 TDM slots MIC1, MIC3 (DAC loopback), MIC2, MIC4.
        audio.capture_roles[0] = XIAOTAI_CHANNEL_MIC;
        audio.capture_roles[1] = XIAOTAI_CHANNEL_REFERENCE;
        audio.capture_roles[2] = XIAOTAI_CHANNEL_MIC;
        audio.capture_roles[3] = XIAOTAI_CHANNEL_UNUSED;
        audio.input_gain_db[0] = audio.input_gain_db[1] = 24;
        audio.mic_inputs = 0x03;
        audio.gain_min_db = audio.gain_max_db = 24;
        audio.echo_coupling_db = XIAOTAI_AUDIO_COUPLING_UNKNOWN;
        audio.capture_mode = XIAOTAI_AUDIO_CAPTURE_BLOCKING;
        audio.playback_channels = 2;
        audio.amplifier = expander_.Amplifier();
        audio.amplifier_enable_ms = 120;
        return xiaotai_audio_device_create(&audio, &mic_, &speaker_);
    }

    static constexpr uint8_t kAddresses[] = {0x18, 0x40, 0x3c};
    xiaotai_i2c_bus_t* bus_ = nullptr;
    ws_cam::Expander expander_;
    ws_cam::Oled oled_;
    xiaotai_line_t power_{};
    int64_t power_since_ = 0;
    bool armed_ = false;
    xiaotai_input_t key_{};
    const xiaotai_input_t* boot_ = nullptr;
    const xiaotai_audio_input_t* mic_ = nullptr;
    const xiaotai_audio_output_t* speaker_ = nullptr;
    const xiaotai_display_t* display_ = nullptr;
    const xiaotai_camera_t* camera_ = nullptr;
};
} // namespace

xiaotai::board::Board& xiaotai::board::SelectedBoard()
{
    static WaveshareCam board;
    return board;
}
