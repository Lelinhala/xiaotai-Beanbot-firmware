#pragma once
#include "xiaotai/parts/bus.h"
#include "xiaotai/port/os.h"
#ifdef ESP_PLATFORM
#include "driver/i2c_master.h"
#endif
namespace ws_cam {
// Register sequence from the local XiaoZhi Waveshare VL6180X driver.
struct RegisterSetting {
    uint16_t reg;
    uint8_t value;
};

// ST AN4545 SR03 mandatory and recommended settings.
constexpr RegisterSetting kRecommendedSettings[] = {
    {0x0207, 0x01}, {0x0208, 0x01}, {0x0096, 0x00}, {0x0097, 0xFD},
    {0x00E3, 0x01}, {0x00E4, 0x03}, {0x00E5, 0x02}, {0x00E6, 0x01},
    {0x00E7, 0x03}, {0x00F5, 0x02}, {0x00D9, 0x05}, {0x00DB, 0xCE},
    {0x00DC, 0x03}, {0x00DD, 0xF8}, {0x009F, 0x00}, {0x00A3, 0x3C},
    {0x00B7, 0x00}, {0x00BB, 0x3C}, {0x00B2, 0x09}, {0x00CA, 0x09},
    {0x0198, 0x01}, {0x01B0, 0x17}, {0x01AD, 0x00}, {0x00FF, 0x05},
    {0x0100, 0x05}, {0x0199, 0x05}, {0x01A6, 0x1B}, {0x01AC, 0x3E},
    {0x01A7, 0x1F}, {0x0030, 0x00},

    {0x0011, 0x10}, // GPIO1: interrupt output.
    {0x010A, 0x30}, // Averaging sample period.
    {0x003F, 0x46}, // ALS gain 1.0 (also keeps the required dark gain).
    {0x0031, 0xFF}, // Range calibration repeat rate.
    {0x0041, 0x63}, // ALS integration time: 100 ms.
    {0x002E, 0x01}, // Run one temperature calibration.
    {0x001B, 0x09}, // Range inter-measurement period: 100 ms.
    {0x003E, 0x31}, // ALS inter-measurement period: 500 ms.
    {0x0014, 0x24}, // Range and ALS interrupt on new sample ready.
};


#ifdef ESP_PLATFORM
class RangeBus {
    i2c_master_dev_handle_t dev_ = nullptr;
public:
    int Attach(xiaotai_i2c_bus_t* bus) {
        i2c_device_config_t cfg{};
        cfg.dev_addr_length=I2C_ADDR_BIT_LEN_7;
        cfg.device_address=0x29;
        cfg.scl_speed_hz=400000;
        return i2c_master_bus_add_device(static_cast<i2c_master_bus_handle_t>(xiaotai_i2c_native(bus)), &cfg, &dev_);
    }
    int Read(uint16_t reg,uint8_t& v) {
        const uint8_t a[]={uint8_t(reg>>8),uint8_t(reg)};
        return i2c_master_transmit_receive(dev_,a,2,&v,1,30);
    }
    int Write(uint16_t reg,uint8_t v) {
        const uint8_t a[]={uint8_t(reg>>8),uint8_t(reg),v};
        return i2c_master_transmit(dev_,a,3,30);
    }
};
#endif

// The AT console owns the device after board initialization.
template<class Bus> class Range : public Bus {
    bool attached_=false;
    int Wait(uint16_t reg,uint8_t mask,uint8_t expected,int64_t end,bool (*abort)()) {
        while (xiaotai_time_us()<end) {
            if (abort && abort()) return XIAOTAI_ERR_TIMEOUT;
            uint8_t v=0;
            int err=this->Read(reg,v);
            if (err) return err;
            if ((v&mask)==expected) return XIAOTAI_OK;
            xiaotai_delay_ms(2);
        }
        return XIAOTAI_ERR_TIMEOUT;
    }
    int Configure() {
        uint8_t id=0,fresh=0;
        int err=this->Read(0,id);
        if (err) return err;
        if (id!=0xb4) return XIAOTAI_ERR_NOT_FOUND;
        if ((err=this->Read(0x16,fresh))) return err;
        if (fresh&1) {
            for (auto row:kRecommendedSettings)
                if ((err=this->Write(row.reg,row.value))) return err;
            if ((err=this->Write(0x16,0))) return err;
        }
        return XIAOTAI_OK;
    }
public:
    int Init(xiaotai_i2c_bus_t* bus) {
        int err=this->Attach(bus);
        attached_=!err;
        return err ? err : Configure();
    }
    static bool Allowed(unsigned mm) { return mm>=25 && mm<=190; }
    int Sample(uint8_t& mm,uint8_t& code,bool (*abort)()=nullptr) {
        mm=0; code=0xff;
        if (!attached_) return XIAOTAI_ERR_INVALID_STATE;
        // In motion, never spend time reinitializing a reset sensor.
        int err=0;
        if (abort) {
            uint8_t fresh=0;
            if ((err=this->Read(0x16,fresh))) return err;
            if (fresh&1) return XIAOTAI_ERR_INVALID_STATE;
        } else err=Configure();
        if (err) return err;
        const auto end=xiaotai_time_us()+(abort?60000:120000);
        if ((err=Wait(0x4d,1,1,end,abort)) || (err=this->Write(0x15,7)) ||
            (err=this->Write(0x18,1))) return err;
        uint8_t status=0, value=0;
        err=Wait(0x4f,7,4,end,abort);
        if (abort && (err || abort())) return err ? err : XIAOTAI_ERR_TIMEOUT;
        if (!err) err=this->Read(0x4d,status);
        if (!err) {
            code=status>>4;
            err=code ? XIAOTAI_FAIL : this->Read(0x62,value);
        }
        int clear=this->Write(0x15,7);
        if (err || clear) return err ? err : clear;
        if (xiaotai_time_us()>=end) return XIAOTAI_ERR_TIMEOUT;
        mm=value;
        return XIAOTAI_OK;
    }
};
} // namespace ws_cam
