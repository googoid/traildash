#include "settings.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

int main() {
  for (const char* value : {"true", "TRUE", "1", "", "typo", "0x00", "0oops", "nan", "2"}) {
    cfg.canListen = true;
    settings::apply((std::string("can_listen = ") + value).c_str());
    assert(cfg.canListen);
  }
  settings::apply("can_listen=0\r\nlog=false\r\nbuzzer=True # yes");
  assert(!cfg.canListen && !cfg.log && cfg.buzzer);
  settings::apply("can_listen=invalid");
  assert(cfg.canListen);
  settings::apply("roll_warn=60\npitch_warn=100");
  assert(cfg.rollWarnDeg == 59 && cfg.rollDangerDeg == 60);
  assert(cfg.pitchWarnDeg == 59 && cfg.pitchDangerDeg == 60);
  assert(settings::update("ecoflow_user=12345"));
  assert(!settings::update("ecoflow_user=12x45"));
  assert(!strcmp(cfg.ecoflowUser, "12345"));

  double odo = 0;
  const auto revision = settings::revision();
  const auto brightness = cfg.backlight;
  for (const char* bad : {"speed_correction=nan", "log_interval=inf", "roll_warn=-inf",
                          "speed_correction=9%", "backlight=", "redline=1e500", "log=yes",
                          "odo=", "odo=-2", "odo=nan", "odo=10000000", "odo=17km",
                          "remote_forward=+xy", "can_listen=0", "can_log=1", "imu_log=1", "air_low=8", "ecoflow_user=42", "unknown=1",
                          "fuel=other", "missing_equals", "sd_error=0"}) {
    assert(!settings::updateFromPhone((std::string("backlight=42\nodo=100\n") + bad).c_str(), odo));
    assert(odo < 0 && cfg.backlight == brightness && settings::revision() == revision);
    assert(cfg.canListen && !cfg.canLog && !strcmp(cfg.ecoflowUser, "12345"));
  }
  assert(!settings::updateFromPhone(("odo=12\nbacklight=5" + std::string(128, ' ')).c_str(), odo));
  assert(odo < 0);
  assert(settings::updateFromPhone("odo=0", odo) && odo == 0 && settings::revision() == revision);
  assert(settings::updateFromPhone("odo=234567.8\nbacklight=62\nspeed_correction=-3.24\nremote_forward=-Y", odo));
  assert(odo == 234567.8 && cfg.backlight == 62 && cfg.speedCorrPct == -3.2f && !strcmp(cfg.remoteForward, "-y"));
  settings::apply("air_low=8\nair_high=30.5");
  assert(cfg.airLowPsi == 8 && cfg.airHighPsi == 30.5f);
  settings::apply("air_low=-1\nair_high=nan");
  assert(cfg.airLowPsi == 8 && cfg.airHighPsi == 30.5f);
  settings::apply("air_low=100");
  assert(cfg.airLowPsi == 99 && cfg.airHighPsi == 100);
  settings::apply("air_low=8\nair_high=30.5");
  // air bag calibration: plausible values only, and never from the phone's settings write
  // the raw bus log is its own switch, off unless asked for, and survives config.txt
  assert(!Settings{}.canLog && Settings{}.canListen);
  settings::apply("can_log=maybe");
  assert(!cfg.canLog);
  settings::apply("can_log=1");
  assert(cfg.canLog && cfg.canListen);
  // so is the IMU recording
  assert(!Settings{}.imuLog);
  settings::apply("imu_log=1");
  assert(cfg.imuLog);
  settings::apply("air_zero_left=321.5\nair_gain_right=1.05\nair_ratiometric=0");
  for (const char* bad : {"air_zero_left=259", "air_zero_right=661", "air_zero_left=nan", "air_gain_left=0.8",
                          "air_gain_right=1.2", "air_gain_middle=1", "air_zero_=500", "air_ratiometric=2"})
    assert(!settings::update(bad) && !settings::updateFromPhone(bad, odo));
  assert(!settings::updateFromPhone("air_zero_left=500", odo));
  // ELM adapter fallback: from the phone too; the name is stored lower case, 23 characters at most
  assert(settings::updateFromPhone("obd_elm=1\nobd_name=VLink", odo) && cfg.obdElm && !strcmp(cfg.obdName, "vlink"));
  assert(!settings::updateFromPhone("obd_elm=2", odo) && cfg.obdElm);
  assert(!settings::updateFromPhone(("obd_name=" + std::string(24, 'x')).c_str(), odo) && !strcmp(cfg.obdName, "vlink"));
  char text[3072];   // = configSize in storage.cpp
  assert(settings::format(text, sizeof text) < sizeof text - 100);   // room for longer values
  assert(settings::format(text, sizeof text) < sizeof text);
  cfg = Settings{};
  settings::apply(text);
  assert(cfg.backlight == 62 && cfg.speedCorrPct == -3.2f && !strcmp(cfg.ecoflowUser, "12345"));
  assert(cfg.airLowPsi == 8 && cfg.airHighPsi == 30.5f);
  assert(cfg.airZeroMv[0] == 321.5f && cfg.airZeroMv[1] == 500 && cfg.airGain[0] == 1 && cfg.airGain[1] == 1.05f);
  assert(!cfg.airRatiometric && cfg.canLog && cfg.imuLog);
  assert(cfg.obdElm && !strcmp(cfg.obdName, "vlink"));   // through config.txt
  settings::formatCompact(text, sizeof text);
  assert(settings::updateFromPhone(text, odo) && odo < 0);
  assert(strstr(text, "obd_elm=1\n") && strstr(text, "obd_name=vlink\n"));
  assert(settings::updateFromPhone("obd_name=", odo) && !cfg.obdName[0]);
  puts("settings tests passed");
}
