// SPDX-License-Identifier: MIT
#pragma once
// This board uses a single OV2640 on a shared, board-owned bus.
// esp_camera_deinit ignores SCCB_Deinit failures. Remember one failed
// teardown until the serialized camera open path can retry it.
extern "C" int __real_SCCB_Deinit(void);
extern "C" int __real_SCCB_Use_Port(int);
namespace ws_cam {
static std::atomic<bool> cleanupPending{false};
static int ReleaseCamera()
{
    const int64_t start=xiaotai_time_us();
    releaseRequested=true;
    // An existing OLED chunk may itself be waiting for the shared bus.
    const bool locked=displayGateReady && xiaotai_mutex_lock(&displayGate,150);
    releaseRequested=false;
    int err=ESP_ERR_TIMEOUT;
    unsigned attempts=0;
    if (locked || !displayGateReady) {
        // The only installed sensor is OV2640. A rejected deletion
        // leaves its single handle intact. Never reset the shared bus.
        for (unsigned i=0;i<5;++i) {
            if (i) xiaotai_delay_ms(2*i);
            ++attempts;
            err=__real_SCCB_Deinit();
            if (err!=ESP_ERR_INVALID_STATE) break;
        }
        if (locked) xiaotai_mutex_unlock(&displayGate);
    }
    cleanupPending=(err!=0);
    XIAOTAI_LOGI("ws-cam","i2c release attempts=%u err=%d gate_timeout=%d elapsed_ms=%u",
        attempts,err,int(!attempts),unsigned((xiaotai_time_us()-start)/1000));
    return err;
}
}
extern "C" int __wrap_SCCB_Deinit(void)
{
    return ws_cam::ReleaseCamera();
}
extern "C" int __wrap_SCCB_Use_Port(int port)
{
    if (ws_cam::cleanupPending.load()) {
        const int err=ws_cam::ReleaseCamera();
        if (err) return err;
    }
    return __real_SCCB_Use_Port(port);
}
