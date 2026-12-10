#include "ds4_bridge.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/uhid.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <utility>

namespace {

constexpr const char* kUhidPath = "/dev/uhid";
constexpr const char* kUinputPath = "/dev/uinput";
constexpr unsigned short kVendor = 0x054c;
constexpr unsigned short kProduct = 0x09cc; /* DualShock 4 v2 */

void bridgeLog(const char* level, const char* message) {
    std::fprintf(stderr, "airxpadfixd[%s][ds4]: %s\n", level, message);
    std::fflush(stderr);
}

void bridgeLogError(const char* operation) {
    std::fprintf(stderr, "airxpadfixd[ERROR][ds4]: %s failed: %s\n", operation,
                 std::strerror(errno));
    std::fflush(stderr);
}

/* DualShock 4 USB HID report descriptor (identical to the verified PoC). */
const unsigned char kDs4ReportDescriptor[] = {
    0x05, 0x01, 0x09, 0x05, 0xa1, 0x01, 0x85, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35,
    0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x04, 0x81, 0x02,
    0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00,
    0x46, 0x3b, 0x01, 0x65, 0x14, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
    0x65, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x0e,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0e, 0x81, 0x02,
    0x06, 0x00, 0xff, 0x09, 0x20, 0x75, 0x06, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x33, 0x09, 0x34,
    0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
    0x06, 0x00, 0xff, 0x09, 0x21, 0x95, 0x36, 0x75, 0x08, 0x81, 0x02,
    0x85, 0x05, 0x09, 0x22, 0x95, 0x1f, 0x91, 0x02, 0xc0,
};

bool setEventBit(int fd, unsigned long request, int value, const char* operation) {
    if (::ioctl(fd, request, value) == 0) return true;
    bridgeLogError(operation);
    return false;
}

bool emitEvent(int fd, unsigned short type, unsigned short code, int value) {
    struct input_event event {};
    event.type = type;
    event.code = code;
    event.value = value;
    return ::write(fd, &event, sizeof(event)) == static_cast<ssize_t>(sizeof(event));
}

bool isControllerKey(unsigned short code) {
    switch (code) {
        case BTN_SOUTH:
        case BTN_EAST:
        case BTN_NORTH:
        case BTN_WEST:
        case BTN_TL:
        case BTN_TR:
        case BTN_SELECT:
        case BTN_START:
        case BTN_MODE:
        case BTN_THUMBL:
        case BTN_THUMBR:
            return true;
        default:
            return false;
    }
}

}  // namespace

Ds4Bridge::~Ds4Bridge() { stop(); }

bool Ds4Bridge::readAbsRanges() {
    struct input_absinfo info {};
    const std::pair<unsigned short, AbsRange*> axes[] = {
        {ABS_X, &lxRange_}, {ABS_Y, &lyRange_}, {ABS_Z, &rxRange_},
        {ABS_RZ, &ryRange_}, {ABS_BRAKE, &l2Range_}, {ABS_GAS, &r2Range_},
    };
    for (const auto& entry : axes) {
        std::memset(&info, 0, sizeof(info));
        if (::ioctl(physicalFd_, EVIOCGABS(entry.first), &info) != 0) {
            bridgeLog("WARN", "physical axis query failed; using signed 16-bit default");
            entry.second->minimum = -32768;
            entry.second->maximum = 32767;
            entry.second->valid = true;
            continue;
        }
        entry.second->minimum = info.minimum;
        entry.second->maximum = info.maximum;
        entry.second->valid = (info.maximum > info.minimum);
    }
    return true;
}

unsigned char Ds4Bridge::scaleToByte(int value, const AbsRange& range) const {
    if (!range.valid || range.maximum <= range.minimum) return 128;
    long output;
    if (range.minimum < 0) {
        const int half = std::max(range.maximum, -range.minimum);
        output = 128L + static_cast<long>(value) * 127L / (half > 0 ? half : 1);
    } else {
        output = static_cast<long>(value - range.minimum) * 255L /
                 (range.maximum - range.minimum);
    }
    output = std::clamp(output, 0L, 255L);
    return static_cast<unsigned char>(output);
}

unsigned char Ds4Bridge::hatFromStick(int x, int y) {
    if (x == 0 && y == 0) return 0x08;
    if (x == 0) return y < 0 ? 0x00 : 0x04;
    if (y == 0) return x > 0 ? 0x02 : 0x06;
    if (x > 0) return y < 0 ? 0x01 : 0x03;
    return y < 0 ? 0x07 : 0x05;
}

bool Ds4Bridge::openPhysical(const std::string& devnode) {
    stop();
    physicalFd_ = ::open(devnode.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (physicalFd_ < 0) {
        bridgeLogError("open physical controller");
        return false;
    }
    if (::ioctl(physicalFd_, EVIOCGRAB, 1) != 0) {
        bridgeLogError("EVIOCGRAB");
        stop();
        return false;
    }
    grabbed_ = true;
    readAbsRanges();
    return true;
}

bool Ds4Bridge::createVirtualDevices(const std::string& /*controllerName*/,
                                     bool preserveBackKey) {
    if (physicalFd_ < 0 || uhidFd_ >= 0) return false;

    uhidFd_ = ::open(kUhidPath, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (uhidFd_ < 0) {
        bridgeLogError("open /dev/uhid");
        return false;
    }

    struct uhid_event event {};
    event.type = UHID_CREATE2;
    std::snprintf(reinterpret_cast<char*>(event.u.create2.name),
                  sizeof(event.u.create2.name), "%s", "Wireless Controller");
    std::snprintf(reinterpret_cast<char*>(event.u.create2.phys),
                  sizeof(event.u.create2.phys), "%s", "uhid/airxds4/input0");
    std::snprintf(reinterpret_cast<char*>(event.u.create2.uniq),
                  sizeof(event.u.create2.uniq), "%s", "00:1A:7D:DA:71:13");
    event.u.create2.bus = BUS_USB;
    event.u.create2.vendor = kVendor;
    event.u.create2.product = kProduct;
    event.u.create2.version = 0x0100;
    event.u.create2.country = 0;
    event.u.create2.rd_size = static_cast<unsigned short>(sizeof(kDs4ReportDescriptor));
    std::memcpy(event.u.create2.rd_data, kDs4ReportDescriptor,
                sizeof(kDs4ReportDescriptor));

    if (::write(uhidFd_, &event, sizeof(event)) != static_cast<ssize_t>(sizeof(event))) {
        bridgeLogError("UHID_CREATE2");
        stop();
        return false;
    }
    bridgeLog("INFO", "Created virtual DS4 054c:09cc (USB) via UHID");
    resetReport();

    if (preserveBackKey) {
        extraKeysFd_ = ::open(kUinputPath, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (extraKeysFd_ < 0 ||
            !setEventBit(extraKeysFd_, UI_SET_EVBIT, EV_KEY, "UI_SET_EVBIT(EV_KEY)") ||
            !setEventBit(extraKeysFd_, UI_SET_KEYBIT, KEY_BACK, "UI_SET_KEYBIT(KEY_BACK)")) {
            bridgeLogError("create extra-key companion");
            stop();
            return false;
        }
        struct uinput_setup setup {};
        std::snprintf(setup.name, sizeof(setup.name), "%s", "AIR X Extra Keys");
        setup.id.bustype = BUS_USB;
        setup.id.vendor = 0x4001;
        setup.id.product = 0x0429;
        setup.id.version = 0x0100;
        if (::ioctl(extraKeysFd_, UI_DEV_SETUP, &setup) != 0 ||
            ::ioctl(extraKeysFd_, UI_DEV_CREATE) != 0) {
            bridgeLogError("UI_DEV_CREATE extra keys");
            stop();
            return false;
        }
        extraKeysCreated_ = true;
    }
    return true;
}

void Ds4Bridge::resetReport() {
    report_.fill(0);
    report_[0] = 0x01; /* DS4 USB input report id */
    report_[1] = 0x80; /* LX center */
    report_[2] = 0x80; /* LY center */
    report_[3] = 0x80; /* RX center */
    report_[4] = 0x80; /* RY center */
    report_[5] = 0x08; /* dpad neutral */
    reportDirty_ = true;
}

void Ds4Bridge::answerGetReport(const struct uhid_event& request) {
    struct uhid_event reply {};
    unsigned char buffer[64];
    const unsigned char reportNumber = request.u.get_report.rnum;
    std::memset(buffer, 0, sizeof(buffer));
    buffer[0] = reportNumber; /* hid-sony validates buf[0] == report number */

    auto set16 = [&buffer](int offset, int value) {
        buffer[offset] = static_cast<unsigned char>(value & 0xff);
        buffer[offset + 1] = static_cast<unsigned char>((value >> 8) & 0xff);
    };
    set16(1, 0);
    set16(3, 0);
    set16(5, 0);
    set16(7, 1024);
    set16(9, -1024);
    set16(11, 1024);
    set16(13, -1024);
    set16(15, 1024);
    set16(17, -1024);
    set16(19, 1024);
    set16(21, 1024);
    set16(23, 8192);
    set16(25, -8192);
    set16(27, 8192);
    set16(29, -8192);
    set16(31, 8192);
    set16(33, -8192);

    reply.type = UHID_GET_REPORT_REPLY;
    reply.u.get_report_reply.id = request.u.get_report.id;
    reply.u.get_report_reply.err = 0;
    reply.u.get_report_reply.size = (reportNumber == 0x02) ? 37 : 64;
    std::memcpy(reply.u.get_report_reply.data, buffer,
                reply.u.get_report_reply.size);
    (void)::write(uhidFd_, &reply, sizeof(reply));
}

void Ds4Bridge::answerSetReport(const struct uhid_event& request) {
    struct uhid_event reply {};
    reply.type = UHID_SET_REPORT_REPLY;
    reply.u.set_report_reply.id = request.u.set_report.id;
    reply.u.set_report_reply.err = 0;
    (void)::write(uhidFd_, &reply, sizeof(reply));
}

bool Ds4Bridge::handleUhidEvent(const struct uhid_event& event) {
    switch (event.type) {
        case UHID_START:
            uhidStarted_ = true;
            bridgeLog("INFO", "UHID_START received; hid-sony bound the device");
            break;
        case UHID_STOP:
            uhidStarted_ = false;
            break;
        case UHID_OPEN:
        case UHID_CLOSE:
            break;
        case UHID_GET_REPORT:
            answerGetReport(event);
            break;
        case UHID_SET_REPORT:
            answerSetReport(event);
            break;
        case UHID_OUTPUT:
            /* Rumble/LED output: ignored in this version (body haptics are separate). */
            break;
        default:
            break;
    }
    return true;
}

bool Ds4Bridge::drainUhid() {
    if (uhidFd_ < 0) return true;
    while (true) {
        struct uhid_event event {};
        const ssize_t size = ::read(uhidFd_, &event, sizeof(event));
        if (size > 0) {
            if (size == static_cast<ssize_t>(sizeof(event))) handleUhidEvent(event);
            continue;
        }
        if (size == 0) return false;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return true;
        if (errno == EINTR) continue;
        bridgeLogError("read /dev/uhid");
        return false;
    }
}

bool Ds4Bridge::forwardEvent(unsigned short type, unsigned short code, int value) {
    if (type == EV_KEY) {
        if (code == KEY_BACK && extraKeysCreated_) {
            if (!emitEvent(extraKeysFd_, EV_KEY, KEY_BACK, value)) return false;
            extraKeysPendingSync_ = true;
            return true;
        }
        if (!isControllerKey(code)) return true;

        unsigned char* byte = nullptr;
        unsigned char mask = 0;
        switch (code) {
            case BTN_SOUTH:  byte = &report_[5]; mask = 0x20; break; /* Cross  */
            case BTN_EAST:   byte = &report_[5]; mask = 0x40; break; /* Circle */
            /* Keycaps were swapped to Xbox layout (Y top, X left) but the
             * firmware still reports the original layout's key codes:
             * BTN_WEST arrives for the top (Y-marked) key, BTN_NORTH for the
             * left (X-marked) key. Swap the DS4 face bits to match position. */
            case BTN_WEST:   byte = &report_[5]; mask = 0x80; break; /* Triangle (top)  */
            case BTN_NORTH:  byte = &report_[5]; mask = 0x10; break; /* Square   (left) */
            case BTN_TL:     byte = &report_[6]; mask = 0x01; break; /* L1 */
            case BTN_TR:     byte = &report_[6]; mask = 0x02; break; /* R1 */
            case BTN_SELECT: byte = &report_[6]; mask = 0x10; break; /* Share */
            case BTN_START:  byte = &report_[6]; mask = 0x20; break; /* Options */
            case BTN_THUMBL: byte = &report_[6]; mask = 0x40; break; /* L3 */
            case BTN_THUMBR: byte = &report_[6]; mask = 0x80; break; /* R3 */
            case BTN_MODE:   byte = &report_[7]; mask = 0x01; break; /* PS */
            default: return true;
        }
        /* Masks on byte 5 (0x10..0x80) never touch the low-nibble dpad. */
        *byte = static_cast<unsigned char>(value ? ((*byte) | mask) : ((*byte) & ~mask));
        reportDirty_ = true;
        return true;
    }

    if (type == EV_ABS) {
        switch (code) {
            case ABS_X: report_[1] = scaleToByte(value, lxRange_); break;
            case ABS_Y: report_[2] = scaleToByte(value, lyRange_); break;
            case ABS_Z: report_[3] = scaleToByte(value, rxRange_); break;
            case ABS_RZ: report_[4] = scaleToByte(value, ryRange_); break;
            case ABS_BRAKE: {
                const unsigned char scaled = scaleToByte(value, l2Range_);
                report_[8] = scaled; /* DS4 USB byte8 = L2 analog (ABS_Z) */
                if (scaled > 8) report_[6] |= 0x04; else report_[6] &= ~0x04;
                break;
            }
            case ABS_GAS: {
                const unsigned char scaled = scaleToByte(value, r2Range_);
                report_[9] = scaled; /* DS4 USB byte9 = R2 analog (ABS_RZ) */
                if (scaled > 8) report_[6] |= 0x08; else report_[6] &= ~0x08;
                break;
            }
            case ABS_HAT0X: hatX_ = value; report_[5] = (report_[5] & 0xf0) | hatFromStick(hatX_, hatY_); break;
            case ABS_HAT0Y: hatY_ = value; report_[5] = (report_[5] & 0xf0) | hatFromStick(hatX_, hatY_); break;
            default: return true;
        }
        reportDirty_ = true;
        return true;
    }

    if (type == EV_SYN && code == SYN_REPORT) {
        if (extraKeysPendingSync_) {
            if (!emitEvent(extraKeysFd_, EV_SYN, SYN_REPORT, 0)) return false;
            extraKeysPendingSync_ = false;
        }
    }
    return true;
}

void Ds4Bridge::submitReport() {
    if (!uhidStarted_ || uhidFd_ < 0) return;
    struct uhid_event event {};
    event.type = UHID_INPUT2;
    event.u.input2.size = report_.size();
    std::memcpy(event.u.input2.data, report_.data(), report_.size());
    (void)::write(uhidFd_, &event, sizeof(event));
    reportDirty_ = false;
    frameCounter_ = static_cast<unsigned char>((frameCounter_ + 1) & 0x3f);
    /* DS4 sequence counter lives in the high 6 bits of byte7; byte8 is L2.
     * Keep bit0 (PS) and bit1 intact. Never write the counter into byte8. */
    report_[7] = static_cast<unsigned char>((report_[7] & 0x03) | ((frameCounter_ & 0x3f) << 2));
}

bool Ds4Bridge::processEvents() {
    if (!drainUhid()) return false;
    if (physicalFd_ >= 0) {
        struct input_event events[64];
        while (true) {
            const ssize_t size = ::read(physicalFd_, events, sizeof(events));
            if (size > 0) {
                if (size % static_cast<ssize_t>(sizeof(struct input_event)) != 0) {
                    bridgeLog("ERROR", "physical controller partial event");
                    return false;
                }
                const size_t count = static_cast<size_t>(size) / sizeof(struct input_event);
                for (size_t i = 0; i < count; ++i) {
                    if (!forwardEvent(events[i].type, events[i].code, events[i].value)) return false;
                }
                continue;
            }
            if (size == 0) {
                bridgeLog("WARN", "physical controller input stream closed");
                return false;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            bridgeLogError("read physical controller");
            return false;
        }
    }
    if (uhidStarted_) submitReport();
    return true;
}

void Ds4Bridge::stop() {
    if (extraKeysFd_ >= 0) {
        if (extraKeysCreated_) ::ioctl(extraKeysFd_, UI_DEV_DESTROY);
        ::close(extraKeysFd_);
    }
    if (uhidFd_ >= 0) {
        if (uhidStarted_) {
            struct uhid_event event {};
            event.type = UHID_DESTROY;
            (void)::write(uhidFd_, &event, sizeof(event));
        }
        ::close(uhidFd_);
    }
    if (physicalFd_ >= 0) {
        if (grabbed_) ::ioctl(physicalFd_, EVIOCGRAB, 0);
        ::close(physicalFd_);
    }
    physicalFd_ = -1;
    uhidFd_ = -1;
    extraKeysFd_ = -1;
    grabbed_ = false;
    uhidStarted_ = false;
    extraKeysCreated_ = false;
    extraKeysPendingSync_ = false;
    reportDirty_ = false;
}
