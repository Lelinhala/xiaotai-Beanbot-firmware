// SPDX-License-Identifier: MIT
#pragma once
#include <cstring>
#include <atomic>
#include "xiaotai/parts/display.h"
#include "xiaotai/port/os.h"

namespace ws_cam {

// CH32V003 register 2: one selects output. Register 3 is a whole byte;
// never read the input port back as an output latch. All owners share it.
class Expander {
    static constexpr uint8_t kPwdn = 1u << 3, kPa = 1u << 4, kBat = 1u << 5;
    static constexpr uint8_t kLed = 1u << 6;
    static constexpr uint8_t kIdle = 0x07 | kPwdn | kBat | kLed; // LCD/TP released, SD deselected
    xiaotai_mutex_t lock_{};
    xiaotai_i2c_bus_t* bus_ = nullptr;
    uint8_t outputs_ = kIdle;

    xiaotai_err_t Write(uint8_t reg, uint8_t value)
    {
        return xiaotai_i2c_write(bus_, 0x24, reg, &value, 1);
    }
    xiaotai_err_t Set(uint8_t bit, bool high)
    {
        if (!xiaotai_mutex_lock(&lock_, 100)) return XIAOTAI_ERR_TIMEOUT;
        const uint8_t next = high ? outputs_ | bit : outputs_ & ~bit;
        const auto err = Write(3, next);
        if (err == XIAOTAI_OK) outputs_ = next;
        xiaotai_mutex_unlock(&lock_);
        return err;
    }
public:
    xiaotai_err_t Init(xiaotai_i2c_bus_t* bus)
    {
        bus_ = bus;
        auto err = xiaotai_mutex_init(&lock_);
        if (err != XIAOTAI_OK) return err;
        // Preload BAT_EN before enabling the outputs. Leave EXIO7 (CHG_DET) as input.
        if ((err = Write(3, kIdle)) != XIAOTAI_OK ||
            (err = Write(2, 0x7f)) != XIAOTAI_OK) return err;
        return Write(3, kIdle);
    }
    xiaotai_line_t Amplifier()
    {
        return {[](void* ctx, bool on) { return static_cast<Expander*>(ctx)->Set(kPa, on); }, nullptr, this};
    }
    xiaotai_line_t Camera()
    {
        return {[](void* ctx, bool on) { return static_cast<Expander*>(ctx)->Set(kPwdn, !on); }, nullptr, this};
    }
    xiaotai_err_t DropBattery() { return Set(kBat, false); }
};

// Shared bus, synchronous VLSB frames. The SH1106 exposes 132 columns;
// the 128 visible columns start at RAM column 2 on this module.
// Serialize OLED bursts against the IDF pre-lock device removal check.
static xiaotai_mutex_t displayGate{};
static bool displayGateReady=false;
static std::atomic<bool> releaseRequested{false};
class Oled {
    xiaotai_i2c_bus_t* bus_ = nullptr;
    bool ready_ = false;
    uint8_t last_[1024]{};
    unsigned valid_=0;

    xiaotai_err_t Write(uint8_t mode, const uint8_t* data, size_t n)
    {
        // Do not retake the gate between chunks while camera close is queued.
        if (releaseRequested.load()) {
            const auto end=xiaotai_time_us()+160000;
            while (releaseRequested.load()) {
                if (xiaotai_time_us()>=end) return XIAOTAI_ERR_TIMEOUT;
                xiaotai_delay_ms(1);
            }
        }
        if (displayGateReady && !xiaotai_mutex_lock(&displayGate,100)) return XIAOTAI_ERR_TIMEOUT;
        const auto err=xiaotai_i2c_write(bus_,0x3c,mode,data,n);
        if (displayGateReady) xiaotai_mutex_unlock(&displayGate);
        return err;
    }
    xiaotai_err_t Switch(bool on)
    {
        const uint8_t cmd = on ? 0xaf : 0xae;
        return Write(0, &cmd, 1);
    }
    xiaotai_err_t Frame(const uint8_t* pixels)
    {
        static constexpr uint8_t blank[32]{};
        for (unsigned page = 0; page < 8; ++page) {
            const unsigned bit=1U<<page;
            auto* saved=last_+page*128;
            if (pixels && (valid_&bit) && !std::memcmp(saved,pixels+page*128,128)) continue;
            valid_ &= ~bit;
            const uint8_t select[] = {uint8_t(0xb0 | page), 0x02, 0x10};
            auto err = Write(0, select, sizeof(select));
            if (err != XIAOTAI_OK) return err;
            for (unsigned col = 0; col < 128; col += sizeof(blank)) {
                err = Write(0x40, pixels ? pixels + page * 128 + col : blank, sizeof(blank));
                if (err != XIAOTAI_OK) return err;
            }
            if (pixels) std::memcpy(saved,pixels+page*128,128);
            else std::memset(saved,0,128);
            valid_|=bit;
        }
        return XIAOTAI_OK;
    }
    xiaotai_err_t Start(xiaotai_display_handles_t* handles)
    {
        if (handles) *handles = {};
        if (ready_) return XIAOTAI_ERR_INVALID_STATE;
        // SH1106 DC-DC, 64 rows, normal image, segment and COM remap.
        constexpr uint8_t setup[] = {0xae, 0xd5, 0x80, 0xa8, 0x3f, 0xd3, 0, 0x40, 0xad, 0x8b,
                                     0xa1, 0xc8, 0xda, 0x12, 0x81, 0x7f, 0xa4, 0xa6};
        auto err = Write(0, setup, sizeof(setup));
        if (err == XIAOTAI_OK) err = Frame(nullptr);
        if (err == XIAOTAI_OK) err = Switch(true);
        if (err != XIAOTAI_OK) { (void)Switch(false); return err; }
        ready_ = true;
        return XIAOTAI_OK;
    }
public:
    xiaotai_panel_t Panel(xiaotai_i2c_bus_t* bus)
    {
        bus_ = bus;
        xiaotai_panel_t panel{};
        panel.self = this;
        panel.start = [](void* ctx, xiaotai_display_handles_t* h) { return static_cast<Oled*>(ctx)->Start(h); };
        panel.stop = [](void* ctx) -> xiaotai_err_t {
            auto* p = static_cast<Oled*>(ctx);
            if (!p->ready_) return XIAOTAI_OK;
            const auto err = p->Switch(false);
            if (err == XIAOTAI_OK) p->ready_ = false;
            return err;
        };
        panel.present = [](void* ctx, const xiaotai_rect_t* a, const void* pixels) -> xiaotai_err_t {
            auto* p = static_cast<Oled*>(ctx);
            if (!p->ready_) return XIAOTAI_ERR_INVALID_STATE;
            if (!pixels || !a || a->x || a->y || a->width != 128 || a->height != 64)
                return XIAOTAI_ERR_INVALID_ARG;
            return p->Frame(static_cast<const uint8_t*>(pixels));
        };
        panel.set_on = [](void* ctx, bool on) -> xiaotai_err_t {
            auto* p = static_cast<Oled*>(ctx);
            if (!p->ready_) return XIAOTAI_ERR_INVALID_STATE;
            return p->Switch(on);
        };
        return panel;
    }
};
} // namespace ws_cam
