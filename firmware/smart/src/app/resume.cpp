#include "resume.h"

#include <SD.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>

#include "../core/smart_if.h"
#include "romcache.h"

constexpr const char *STATE_PATH = "/smart.sav";
constexpr const char *STATE_TEMP_PATH = "/smart.tmp";  // written first, then renamed: a power cut never leaves half a state
// "SMS2"; "SMS1" is what firmware up to 0.9.11 wrote: the same without savesCrc. It is taken as it comes, once.
constexpr uint32_t FILE_MAGIC = 0x32534d53, OLD_FILE_MAGIC = 0x31534d53;

struct FileHeader {
  uint32_t magic, bytes, crc;
  uint32_t savesCrc;  // of the game's own save in /smart.bin when the state was written
};
constexpr size_t OLD_HEADER_BYTES = offsetof(FileHeader, savesCrc);

void resumeDrop() {
  if (!romCacheOnCard())
    return;
  romCacheLock();
  if (SD.exists(STATE_PATH))
    SD.remove(STATE_PATH);
  romCacheUnlock();
}

bool resumeSave() {
  if (!romCacheOnCard())
    return false;
  while (romCacheDirty()) {  // the state is only good together with the pages the game saved up to now
    if (!romCacheSaveStep()) {
      Serial.println("[smart] the game's pages could not all be saved: no resume state");
      resumeDrop();
      return false;
    }
  }
  const size_t bytes = sm_state_size();
  uint8_t *state = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  if (!state)
    return false;
  sm_state_save(state);
  const FileHeader header = {FILE_MAGIC, (uint32_t)bytes, esp_rom_crc32_le(0, state, bytes), romCacheSavesCrc()};
  romCacheLock();
  File f = SD.open(STATE_TEMP_PATH, FILE_WRITE);
  bool ok = f && f.write((const uint8_t *)&header, sizeof header) == sizeof header && f.write(state, bytes) == bytes;
  if (f)
    f.close();
  if (ok) {
    SD.remove(STATE_PATH);
    ok = SD.rename(STATE_TEMP_PATH, STATE_PATH);
  }
  romCacheUnlock();
  free(state);
  Serial.printf(ok ? "[smart] state saved for the next start (%u bytes)\n" : "[smart] could not save the state (%u bytes)\n",
                (unsigned)bytes);
  return ok;
}

bool resumeLoad() {
  if (!romCacheOnCard())
    return false;
  const uint32_t savesNow = romCacheSavesCrc();
  romCacheLock();
  File f = SD.open(STATE_PATH, FILE_READ);
  if (!f) {
    romCacheUnlock();
    return false;
  }
  const size_t bytes = sm_state_size();
  FileHeader header = {};
  uint8_t *state = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  bool ok = state && f.read((uint8_t *)&header, OLD_HEADER_BYTES) == OLD_HEADER_BYTES && header.bytes == bytes &&
            (header.magic == OLD_FILE_MAGIC ||
             (header.magic == FILE_MAGIC && f.read((uint8_t *)&header.savesCrc, sizeof header.savesCrc) == sizeof header.savesCrc));
  const bool otherGame = ok && header.magic == FILE_MAGIC && header.savesCrc != savesNow;
  ok = ok && !otherGame && f.read(state, bytes) == bytes && esp_rom_crc32_le(0, state, bytes) == header.crc;
  f.close();
  SD.remove(STATE_PATH);  // used once: after this the game's own saves are what count
  romCacheUnlock();
  if (ok)
    ok = sm_state_load(state, bytes) == 0;
  free(state);
  Serial.println(ok          ? "[smart] resumed where it was"
                 : otherGame ? "[smart] the saved state belongs to another save than /smart.bin has now: not used, the game starts from its own"
                             : "[smart] the saved state does not fit this build: starting afresh");
  return ok;
}
