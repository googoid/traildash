// CAN wiring diagnostics for the serial console: the loopback self-test ('k', bench firmware
// only) and the listen-only sniff ('x'). The OBD task (obd.cpp) runs them.
//
// Both stop the CAN driver and install it again in a mode of their own. True: the driver was
// taken down, the caller starts it again in its normal mode. False: nothing was touched.
#pragma once

namespace obddiag {

using Log = void (*)(const char* fmt, ...);

// `allowed`: the settings let this firmware transmit test frames (obdproto::CanPlan::selfTest).
bool selfTest(Log log, bool allowed);
bool sniff(Log log);

}  // namespace obddiag
