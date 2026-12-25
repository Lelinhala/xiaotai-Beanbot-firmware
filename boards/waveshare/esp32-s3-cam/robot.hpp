// SPDX-License-Identifier: MIT
#pragma once
#include <atomic>
#include <cstdio>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace ws_cam {
// Bit 0 reserves both chips for one AT or AI operation. Bit 1 inhibits
// all new operations until the stop worker has disabled the outputs.
static std::atomic<unsigned> gate{0};
// Bit 2 cancels an AI job. Bit 3 identifies an AT lease.
static bool Interrupted() { return (gate.load()&6)!=0; }
struct Lease {
    bool held=false;
    Lease() {
        unsigned free=0;
        held=gate.compare_exchange_strong(free,9);
    }
    ~Lease() { if (held) gate.fetch_and(2U); }
};
static TaskHandle_t worker=nullptr;
static std::atomic<bool> done[2]{};
static char result[2][192];
static int argument, durationMs;
enum class Op { Move, Hold, Head, Distance };
static Op action;
static int64_t submitted;
static std::atomic<int64_t> liveDeadlineUs{0};
static std::atomic<bool> liveActive{false}, liveCancel{false};
static std::atomic<int> servoAngle{35};
static std::atomic<int> servoNextAngle{35};
static std::atomic<bool> servoLive{false}, servoQueued{false};
static std::atomic_flag servoQueueLock=ATOMIC_FLAG_INIT;
static constexpr unsigned kLiveTtlMinMs=100, kLiveTtlMaxMs=1000;
static void LockServoQueue() { while (servoQueueLock.test_and_set(std::memory_order_acquire)) {} }
static void UnlockServoQueue() { servoQueueLock.clear(std::memory_order_release); }
static bool LiveStopping()
{
    return liveCancel.load() || Interrupted() ||
           xiaotai_time_us()>=liveDeadlineUs.load();
}
static void Complete(int slot,const char *status,const char *fields="")
{
    snprintf(result[slot],sizeof(result[slot]),"{\"ok\":%s,\"status\":\"%s\"%s}",
             !strcmp(status,"ok")?"true":"false",status,fields);
    done[slot]=true;
}
static int64_t deadline;
static bool MotionDone() { return Interrupted() || xiaotai_time_us()>=deadline; }

static void RangeFailure(const char* phase,int err,uint8_t code)
{
#ifdef ESP_PLATFORM
    XIAOTAI_LOGE("ws-cam","tof phase=%s err=0x%x status=%u",phase,unsigned(err),unsigned(code));
#else
    (void)phase; (void)err; (void)code;
#endif
    Complete(0,"sensor_error",",\"blocked\":true");
}
static void Travel()
{
    if (argument<0 || argument>3 || durationMs<100 || durationMs>3000)
        return Complete(0,"invalid_params");
    if (!drive.Ready() || drive.Stop()) return Complete(0,"driver_error");
    xiaotai_delay_ms(20); // reversal dead time, only once
    if (Interrupted()) return Complete(0,"cancelled");
    uint8_t mm=0,code=0;
    if (int e=tof.Sample(mm,code)) return RangeFailure("preflight",e,code);
    char fields[96];
    if (!tof.Allowed(mm)) {
        snprintf(fields,sizeof(fields),",\"blocked\":true,\"mm\":%u",unsigned(mm));
        return Complete(0,"blocked",fields);
    }
    if (Interrupted()) return Complete(0,"cancelled");
    const int64_t start=xiaotai_time_us();
    deadline=start+int64_t(durationMs)*1000;
    int rangeErr=0;
    const char *failure=nullptr;
    // No early returns once a wheel may be energized.
    if (drive.BeginPair(argument==0 || argument==3,argument==0 || argument==2,MotionDone))
        failure="driver_error";
    while (!failure && !MotionDone()) {
        int err=tof.Sample(mm,code,MotionDone);
        if (err) {
            if (!MotionDone()) rangeErr=err;
            break;
        }
        if (!tof.Allowed(mm)) { failure="blocked"; break; }
        xiaotai_delay_ms(2);
    }
    const int stop=drive.Stop();
    if (stop) return Complete(0,"driver_error");
    if (rangeErr) return RangeFailure("moving",rangeErr,code);
    if (failure && !strcmp(failure,"blocked")) {
        snprintf(fields,sizeof(fields),",\"blocked\":true,\"mm\":%u",unsigned(mm));
        return Complete(0,failure,fields);
    }
    if (failure) return Complete(0,failure);
    if (Interrupted()) return Complete(0,"cancelled");
    snprintf(fields,sizeof(fields),",\"duration_ms\":%d",durationMs);
    Complete(0,"ok",fields);
}
static constexpr unsigned kCliffStopMm=190;
static void Hold()
{
    if (argument<0 || argument>3 || durationMs<int(kLiveTtlMinMs) || durationMs>int(kLiveTtlMaxMs)) {
        liveActive=false;
        return Complete(0,"invalid_params");
    }
    if (!drive.Ready() || drive.Stop()) {
        liveActive=false;
        return Complete(0,"driver_error");
    }
    Pca9685::Wait(20,LiveStopping);
    char fields[96];
    uint8_t mm=0,code=0;
    bool cliff=false;
    if (!LiveStopping() && argument==0) {
        const int err=tof.Sample(mm,code,LiveStopping);
        if (!LiveStopping() && (err!=XIAOTAI_OK || mm>kCliffStopMm)) cliff=true;
    }
    const char *failure=LiveStopping()?"cancelled":nullptr;
    if (!failure && !cliff &&
        drive.BeginPair(argument==0 || argument==3,argument==0 || argument==2,LiveStopping))
        failure="driver_error";
    // Only live forward has cliff protection: a valid >190 mm reading, an
    // out-of-range/no-target status, or an invalid reading all stop it.
    // Reverse/turn do not read VL6180X and have no distance restriction.
    while (!failure && !cliff && !LiveStopping()) {
        if (argument==0) {
            const int err=tof.Sample(mm,code,LiveStopping);
            if (LiveStopping()) break;
            if (err!=XIAOTAI_OK || mm>kCliffStopMm) { cliff=true; break; }
        }
        xiaotai_delay_ms(5);
    }
    const int stop=drive.Stop();
    liveActive=false;
    if (stop) return Complete(0,"driver_error");
    if (cliff) {
        snprintf(fields,sizeof(fields),",\"cliff\":true,\"mm\":%u",unsigned(mm));
        return Complete(0,"cliff",fields);
    }
    if (failure) return Complete(0,failure);
    Complete(0,"ok");
}
static void Execute()
{
    if (Interrupted() || xiaotai_time_us()-submitted>300000) {
        if (action==Op::Hold) liveActive=false;
        if (action==Op::Head) {
            LockServoQueue();
            servoLive=false;
            servoQueued=false;
            UnlockServoQueue();
        }
        return Complete(0,"cancelled");
    }
    char fields[96];
    if (action==Op::Head) {
        const bool live_servo=servoLive.load();
        for (;;) {
            const int e=drive.Servo(argument,Interrupted);
            if (e) {
                LockServoQueue();
                servoLive=false;
                servoQueued=false;
                UnlockServoQueue();
                snprintf(fields,sizeof(fields),",\"target_angle\":%d",argument);
                return Complete(0,"driver_error",fields);
            }
            LockServoQueue();
            if (!servoQueued.exchange(false)) {
                servoLive=false;
                if (!live_servo) servoAngle=argument;
                UnlockServoQueue();
                break;
            }
            argument=servoNextAngle.load();
            UnlockServoQueue();
        }
        snprintf(fields,sizeof(fields),",\"target_angle\":%d",argument);
        return Complete(0,Interrupted()?"cancelled":"ok",fields);
    }
    if (action==Op::Hold) return Hold();
    if (action==Op::Move) return Travel();
    uint8_t mm,code;
    if (int e=tof.Sample(mm,code)) return RangeFailure("query",e,code);
    snprintf(fields,sizeof(fields),",\"mm\":%u,\"blocked\":%s",unsigned(mm),tof.Allowed(mm)?"false":"true");
    Complete(0,"ok",fields);
}
static void Worker(void*)
{
    for (;;) {
        uint32_t flags=0;
        xTaskNotifyWait(0,UINT32_MAX,&flags,portMAX_DELAY);
        if (flags&1) {
            Execute();
            gate.fetch_and(2U);
        }
        if (flags&2) {
            // A stop can race an AT command. Do not touch the bus until it exits.
            while (gate.load()&1) vTaskDelay(1);
            Complete(1,drive.Stop()?"driver_error":"ok");
            gate.fetch_and(~2U);
        }
    }
}
extern "C" void ws_robot_cancel()
{
    unsigned expected=1;
    gate.compare_exchange_strong(expected,5);
}
extern "C" bool ws_robot_hold_start(int direction,unsigned ttl_ms)
{
    if (!worker || direction<0 || direction>3 ||
        ttl_ms<kLiveTtlMinMs || ttl_ms>kLiveTtlMaxMs) return false;
    unsigned free=0;
    if (!gate.compare_exchange_strong(free,1)) return false;
    done[0]=false;
    liveCancel=false;
    servoLive=false;
    servoQueued=false;
    const int64_t now=xiaotai_time_us();
    submitted=now;
    liveDeadlineUs=now+int64_t(ttl_ms)*1000;
    liveActive=true;
    action=Op::Hold;
    argument=direction;
    durationMs=int(ttl_ms);
    xTaskNotify(worker,1,eSetBits);
    return true;
}
extern "C" bool ws_robot_hold_refresh(unsigned ttl_ms)
{
    if (!worker || ttl_ms<kLiveTtlMinMs || ttl_ms>kLiveTtlMaxMs || !liveActive.load()) return false;
    const int64_t now=xiaotai_time_us();
    if (Interrupted() || liveCancel.load() || now>=liveDeadlineUs.load()) return false;
    liveDeadlineUs=now+int64_t(ttl_ms)*1000;
    return true;
}
extern "C" void ws_robot_hold_stop()
{
    if (!liveActive.load()) return;
    liveCancel=true;
    liveDeadlineUs=0;
}
// AT may interrupt an AI operation without waiting for the owner timer.
// Reserve the stop bit so no other action can slip in before verification.
static int ConsoleStop()
{
    if (gate.fetch_or(2)&2) return XIAOTAI_ERR_BUSY;
    while (gate.load()&1) vTaskDelay(1);
    const int err=drive.Stop();
    gate.fetch_and(~2U);
    return err;
}
extern "C" bool ws_robot_submit(const char *name,int value,int ms)
{
    if (!worker) return false;
    if (!strcmp(name,"robot_stop")) {
        if (gate.fetch_or(2)&2) return false;
        done[1]=false;
        xTaskNotify(worker,2,eSetBits);
        return true;
    }
    unsigned free=0;
    if (!gate.compare_exchange_strong(free,1)) return false;
    done[0]=false;
    servoLive=false;
    servoQueued=false;
    action=!strcmp(name,"robot_move")?Op::Move:!strcmp(name,"robot_head")?Op::Head:Op::Distance;
    argument=value;
    durationMs=ms;
    submitted=xiaotai_time_us();
    xTaskNotify(worker,1,eSetBits);
    return true;
}
extern "C" int ws_robot_servo_get()
{
    return servoAngle.load();
}
extern "C" bool ws_robot_servo_set(int angle)
{
    if (!worker || angle<0 || angle>70) return false;
    LockServoQueue();
    if (gate.load()==1 && servoLive.load()) {
        servoNextAngle=angle;
        servoQueued=true;
        servoAngle=angle;
        UnlockServoQueue();
        return true;
    }
    UnlockServoQueue();
    unsigned free=0;
    if (!gate.compare_exchange_strong(free,1)) return false;
    done[0]=false;
    action=Op::Head;
    argument=angle;
    durationMs=0;
    submitted=xiaotai_time_us();
    LockServoQueue();
    servoLive=true;
    servoQueued=false;
    servoNextAngle=angle;
    servoAngle=angle;
    UnlockServoQueue();
    xTaskNotify(worker,1,eSetBits);
    return true;
}
extern "C" bool ws_robot_poll(int slot,char *out,size_t n)
{
    if (!done[slot]) return false;
    snprintf(out,n,"%s",result[slot]);
    return true;
}
static void StartRobot()
{
    if (!worker && xTaskCreate(Worker,"ws_robot",4096,nullptr,5,&worker)!=pdPASS)
        XIAOTAI_LOGE("ws-cam","robot worker unavailable");
}
}
