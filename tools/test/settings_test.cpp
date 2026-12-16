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
                          "remote_forward=+xy", "can_listen=0", "ecoflow_user=42", "unknown=1",
                          "fuel=other", "missing_equals", "sd_error=0"}) {
    assert(!settings::updateFromPhone((std::string("backlight=42\nodo=100\n") + bad).c_str(), odo));
    assert(odo < 0 && cfg.backlight == brightness && settings::revision() == revision);
    assert(cfg.canListen && !strcmp(cfg.ecoflowUser, "12345"));
  }
  assert(!settings::updateFromPhone(("odo=12\nbacklight=5" + std::string(128, ' ')).c_str(), odo));
  assert(odo < 0);
  assert(settings::updateFromPhone("odo=0", odo) && odo == 0 && settings::revision() == revision);
  assert(settings::updateFromPhone("odo=234567.8\nbacklight=62\nspeed_correction=-3.24\nremote_forward=-Y", odo));
  assert(odo == 234567.8 && cfg.backlight == 62 && cfg.speedCorrPct == -3.2f && !strcmp(cfg.remoteForward, "-y"));
  char text[2048];
  assert(settings::format(text, sizeof text) < sizeof text);
  cfg = Settings{};
  settings::apply(text);
  assert(cfg.backlight == 62 && cfg.speedCorrPct == -3.2f && !strcmp(cfg.ecoflowUser, "12345"));
  settings::formatCompact(text, sizeof text);
  assert(settings::updateFromPhone(text, odo) && odo < 0);
  puts("settings tests passed");
}
