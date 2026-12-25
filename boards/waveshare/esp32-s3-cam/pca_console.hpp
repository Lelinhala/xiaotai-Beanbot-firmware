// SPDX-License-Identifier: MIT
#pragma once
#include <cstring>
#include "xiaotai/at.h"
#include "pca9685.hpp"
#include "vl6180x.hpp"

namespace ws_cam {
static Pca9685 drive;
static Range<RangeBus> tof;
}
#ifdef ESP_PLATFORM
#include "robot.hpp"
#else
namespace ws_cam {
struct Lease { bool held=true; };
static constexpr bool (*Interrupted)()=nullptr;
}
#endif
namespace ws_cam {
static int Measure(const xiaotai_reply_t* reply,bool guard)
{
    uint8_t mm,code;
    const int err=tof.Sample(mm,code);
    if (err) {
        xiaotai_at_printf(reply,"+TOF: valid=0 error=%d code=%u blocked=1",err,unsigned(code));
        return err;
    }
    const bool allowed=tof.Allowed(mm);
    if (!guard || !allowed)
        xiaotai_at_printf(reply,"+TOF: valid=1 mm=%u blocked=%d",unsigned(mm),int(!allowed));
    return guard && !allowed ? XIAOTAI_ERR_INVALID_STATE : XIAOTAI_OK;
}
static int RangeCommand(int argc,const char* const*,const xiaotai_reply_t* reply)
{
    Lease lock;
    if (!lock.held) return XIAOTAI_ERR_BUSY;
    return argc==1 ? Measure(reply,false) : XIAOTAI_ERR_INVALID_ARG;
}
static xiaotai_err_t Control(int argc, const char* const* argv, const xiaotai_reply_t* reply)
{
#ifdef ESP_PLATFORM
    if (argc==2 && !std::strcmp(argv[1],"STOP")) return ConsoleStop();
#endif
    Lease lock;
    if (!lock.held) return XIAOTAI_ERR_BUSY;
    if (argc == 1) {
        xiaotai_at_printf(reply, "+PCA: ready=%d addr=0x41 hz=50 L=13,14 R=11,12 servo=15", int(drive.Ready()));
        return XIAOTAI_OK;
    }
    if (argc == 2 && !std::strcmp(argv[1],"STOP")) return drive.Stop();
    if (argc == 3 && !std::strcmp(argv[1],"SERVO")) {
        unsigned angle=0;
        if (!*argv[2]) return XIAOTAI_ERR_INVALID_ARG;
        for (auto p=argv[2]; *p; ++p) {
            if (*p<'0' || *p>'9') return XIAOTAI_ERR_INVALID_ARG;
            angle=angle*10+unsigned(*p-'0');
            if (angle>70) return XIAOTAI_ERR_INVALID_ARG;
        }
        const auto result=drive.Servo(angle,Interrupted);
#ifdef ESP_PLATFORM
        if (result==XIAOTAI_OK) servoAngle=static_cast<int>(angle);
#endif
        return result;
    }
    if (argc == 3 && (!std::strcmp(argv[1],"L") || !std::strcmp(argv[1],"R")) &&
        (!std::strcmp(argv[2],"F") || !std::strcmp(argv[2],"B")))
    {
        int err=drive.Stop();
        for (int i=0; !err && i<3; ++i) {
            err=Measure(reply,true);
            if (!err) err=drive.Jog(argv[1][0]=='L',argv[2][0]=='F',Interrupted);
        }
        return err;
    }
    return XIAOTAI_ERR_INVALID_ARG;
}
} // namespace ws_cam
