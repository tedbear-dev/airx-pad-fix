#pragma once

#include <array>
#include <linux/input.h>
#include <linux/uhid.h>
#include <string>

/*
 * Ds4Bridge presents the AIR X physical gamepad to Android as a virtual
 * DualShock 4 (054c:09cc, USB bus) through /dev/uhid. The kernel hid-sony
 * driver binds it and produces a real evdev + hidraw device, which PS Remote
 * Play accepts as a standard controller.
 *
 * Interface mirrors XboxProxy so ControllerSwitcher can drive either mode
 * through the same code path. Additional uhidFd() lets the main poll loop
 * service UHID_GET_REPORT (calibration) and UHID_START/OUTPUT events.
 */
class Ds4Bridge {
  public:
    Ds4Bridge() = default;
    ~Ds4Bridge();

    Ds4Bridge(const Ds4Bridge&) = delete;
    Ds4Bridge& operator=(const Ds4Bridge&) = delete;

    bool openPhysical(const std::string& devnode);
    bool createVirtualDevices(const std::string& controllerName, bool preserveBackKey);
    bool processEvents();
    void stop();

    int physicalFd() const { return physicalFd_; }
    int uhidFd() const { return uhidFd_; }
    /* active() = hid-sony completed probe; created() = UHID device exists (may still be probing). */
    bool active() const { return uhidStarted_; }
    bool created() const { return uhidFd_ >= 0; }
    bool hasPhysical() const { return physicalFd_ >= 0; }

  private:
    struct AbsRange {
        int minimum = 0;
        int maximum = 0;
        bool valid = false;
    };

    bool drainUhid();
    bool handleUhidEvent(const struct ::uhid_event& event);
    void answerGetReport(const struct ::uhid_event& request);
    void answerSetReport(const struct ::uhid_event& request);
    bool forwardEvent(unsigned short type, unsigned short code, int value);
    void submitReport();
    void resetReport();
    bool readAbsRanges();
    unsigned char scaleToByte(int value, const AbsRange& range) const;

    static unsigned char hatFromStick(int hatX, int hatY);

    int physicalFd_ = -1;
    int uhidFd_ = -1;
    int extraKeysFd_ = -1;
    bool grabbed_ = false;
    bool uhidStarted_ = false;
    bool extraKeysCreated_ = false;
    bool extraKeysPendingSync_ = false;
    bool reportDirty_ = false;

    std::array<unsigned char, 64> report_{};
    unsigned char frameCounter_ = 0;

    int hatX_ = 0;
    int hatY_ = 0;

    AbsRange lxRange_;
    AbsRange lyRange_;
    AbsRange rxRange_;
    AbsRange ryRange_;
    AbsRange l2Range_;
    AbsRange r2Range_;
};
