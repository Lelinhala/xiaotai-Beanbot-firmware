// SPDX-License-Identifier: MIT
#pragma once
#include "xiaotai/parts/bus.h"
#include "xiaotai/port/os.h"

namespace ws_cam {
// Dedicated PCA9685. The clock is shared by all 16 outputs.
// The shared robot gate serializes commands. No autonomous motion.
class Pca9685 {
    static constexpr uint8_t addr = 0x41;
    static constexpr uint8_t first = 0x06 + 4 * 11;
    xiaotai_i2c_bus_t* bus_ = nullptr;
    bool ready_ = false;
    xiaotai_err_t Reg(uint8_t reg, uint8_t value)
    {
        return xiaotai_i2c_write(bus_, addr, reg, &value, 1);
    }
    xiaotai_err_t Pulse(unsigned ch, unsigned ticks)
    {
        const uint8_t data[] = {0, 0, uint8_t(ticks), uint8_t(ticks >> 8)};
        return xiaotai_i2c_write(bus_, addr, 6 + 4*ch, data, 4);
    }
public:
    bool Ready() const { return ready_; }
    xiaotai_err_t Stop()
    {
        if (!bus_) return XIAOTAI_ERR_INVALID_STATE;
        // Individual FULL_OFF writes also work after a controller reset (AI=0).
        xiaotai_err_t result = XIAOTAI_OK;
        for (unsigned i=0; i<5; ++i) {
            auto err = Reg(first+4*i+3, 0x10);
            if (err != XIAOTAI_OK) err = Reg(first+4*i+3, 0x10);
            if (err != XIAOTAI_OK) result = err;
        }
        if (result != XIAOTAI_OK) {
            ready_ = false;
            (void)Reg(0xfd, 0x10); // last resort: ALL_LED_OFF_H
        }
        return result;
    }
    xiaotai_err_t Init(xiaotai_i2c_bus_t* bus)
    {
        ready_ = false;
        bus_ = bus;
        auto err = xiaotai_i2c_probe(bus_, addr);
        if (err != XIAOTAI_OK) return err;
        if ((err=Stop()) != XIAOTAI_OK ||
            (err=Reg(0,0x30)) != XIAOTAI_OK || // SLEEP + auto increment
            (err=Reg(0xfe,121)) != XIAOTAI_OK || // 25 MHz / (4096 * 122)
            (err=Reg(1,0x04)) != XIAOTAI_OK ||
            (err=Reg(0,0x20)) != XIAOTAI_OK) return err;
        xiaotai_delay_ms(2);
        if ((err=Reg(0,0xa0)) != XIAOTAI_OK) return err;
        uint8_t mode=0, scale=0;
        if ((err=xiaotai_i2c_read(bus_,addr,0,&mode,1)) != XIAOTAI_OK ||
            (err=xiaotai_i2c_read(bus_,addr,0xfe,&scale,1)) != XIAOTAI_OK) return err;
        if ((mode & 0x70)!=0x20 || scale!=121) return XIAOTAI_ERR_INVALID_STATE;
        ready_=true;
        return XIAOTAI_OK;
    }
    using Cancel = bool (*)();
    static void Wait(unsigned ms,Cancel cancel)
    {
        if (!cancel) return xiaotai_delay_ms(ms);
        for (unsigned i=0;i<ms && !cancel();i+=10) xiaotai_delay_ms(10);
    }
    // Caller owns the gate and must Stop even after a partial write.
    xiaotai_err_t BeginPair(bool leftForward,bool rightForward,Cancel cancel)
    {
        if (!ready_) return XIAOTAI_ERR_INVALID_STATE;
        constexpr unsigned duty=2048; // 50% for continuous drive
        if (cancel()) return XIAOTAI_OK;
        auto err=Pulse(leftForward?13:14,duty);
        if (!err && !cancel()) err=Pulse(rightForward?12:11,duty);
        return err;
    }
    xiaotai_err_t Jog(bool left, bool forward,Cancel cancel=nullptr)
    {
        if (!ready_) return XIAOTAI_ERR_INVALID_STATE;
        auto err=Stop();
        if (err!=XIAOTAI_OK) return err;
        Wait(20,cancel);
        if (cancel && cancel()) return XIAOTAI_ERR_BUSY;
        // Right motor is physically reversed. Pulse only one wheel at 70%.
        err=Pulse(left ? (forward ? 13 : 14) : (forward ? 12 : 11),2867);
        if (err==XIAOTAI_OK) Wait(50,cancel);
        const auto stop=Stop();
        return stop==XIAOTAI_OK ? err : stop;
    }
    xiaotai_err_t Servo(unsigned angle,Cancel cancel=nullptr)
    {
        if (!ready_) return XIAOTAI_ERR_INVALID_STATE;
        if (angle>70) return XIAOTAI_ERR_INVALID_ARG;
        const unsigned us=1000+(778*angle+35)/70;
        auto err=Stop();
        if (err!=XIAOTAI_OK) return err;
        if (cancel && cancel()) return XIAOTAI_ERR_BUSY;
        err=Pulse(15,(us*4096+10000)/20000);
        if (err==XIAOTAI_OK) Wait(500,cancel);
        const auto stop=Stop();
        return stop==XIAOTAI_OK ? err : stop;
    }
};
} // namespace ws_cam
