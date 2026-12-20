// Firmware update, the flash side (see ota.h): install the image staged on the SD card, and
// the trial of a newly installed firmware.
#include "ota.h"
#include "sha256.h"
#include "storage.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>

// The Arduino core would mark a new firmware as good before setup() even runs. Here it has to
// show frames for a while first (main.cpp, ota::confirm): one that crashes or hangs before
// that is reset by the watchdog, and the bootloader starts the previous firmware again.
extern "C" bool verifyRollbackLater() { return true; }

namespace ota {

static int8_t trial = -1;   // -1 not looked up yet

bool onTrial() {
  if (trial < 0) {
    const esp_partition_t* run = esp_ota_get_running_partition();
    esp_ota_img_states_t s;
    trial = run && esp_ota_get_state_partition(run, &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY;
    Serial.printf("[ota] running from %s%s\n", run ? run->label : "?", trial ? ", a new firmware on trial" : "");
  }
  return trial > 0;
}

bool confirm() {
  trial = 0;
  const bool ok = esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
  Serial.println(ok ? "[ota] new firmware kept" : "[ota] marking the new firmware as good FAILED");
  return ok;
}

bool installStaged(bool& failed) {
  size_t size = 0;
  uint8_t want[SHA_LEN];
  failed = false;
  if (!storage::openUpdate(size, want)) return false;
  failed = true;
  const uint32_t t0 = millis();
  Serial.printf("[ota] installing the update from the card, %u bytes\n", (unsigned)size);
  if (onTrial()) confirm();   // an update can't be written over a firmware still on trial

  const esp_partition_t* part = esp_ota_get_next_update_partition(nullptr);
  esp_ota_handle_t handle = 0;
  esp_err_t e = !part || size > part->size ? ESP_ERR_INVALID_SIZE : esp_ota_begin(part, size, &handle);
  if (e != ESP_OK) {
    Serial.printf("[ota] can't start: %s\n", esp_err_to_name(e));
    storage::closeUpdate();
    return false;
  }

  // Internal RAM: the card reads into it directly, and flash can't be written from PSRAM.
  uint8_t small[512];
  size_t chunk = 4096;
  uint8_t* buf = (uint8_t*)heap_caps_malloc(chunk, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  if (!buf) { buf = small; chunk = sizeof small; }
  Sha256 sha;
  size_t done = 0;
  while (e == ESP_OK && done < size) {
    const int n = storage::readUpdate(buf, size - done < chunk ? size - done : chunk);
    if (n <= 0) { e = ESP_FAIL; Serial.println("[ota] reading the card failed"); break; }
    sha.add(buf, n);
    e = esp_ota_write(handle, buf, n);
    done += n;
  }
  if (buf != small) heap_caps_free(buf);
  storage::closeUpdate();

  uint8_t got[SHA_LEN];
  sha.finish(got);
  if (e == ESP_OK && memcmp(got, want, SHA_LEN) != 0) {
    e = ESP_ERR_INVALID_CRC;
    Serial.println("[ota] the image on the card is damaged (checksum)");
  }
  if (e != ESP_OK) {
    esp_ota_abort(handle);
    Serial.printf("[ota] update FAILED: %s\n", esp_err_to_name(e));
    return false;
  }
  e = esp_ota_end(handle);   // checks the image itself
  if (e == ESP_OK) e = esp_ota_set_boot_partition(part);
  if (e != ESP_OK) {
    Serial.printf("[ota] update FAILED: %s\n", esp_err_to_name(e));
    return false;
  }
  Serial.printf("[ota] written to %s in %u ms, restarting into it\n", part->label, (unsigned)(millis() - t0));
  failed = false;
  return true;
}

}  // namespace ota
