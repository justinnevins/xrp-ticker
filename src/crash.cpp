// Last crash report from the flash core dump. See crash.h.
#include "crash.h"

#include <Arduino.h>
#include <esp_app_desc.h>
#include <esp_core_dump.h>

#include "serial_cmd.h"

namespace {

bool g_have = false;
String g_task, g_cause, g_pc, g_bt, g_elf;

const char *causeName(uint32_t c) {
  // 64 + n: pseudo causes from the panic handler (level-4 interrupt).
  static const char *pseudo[] = {"Unknown reason",          "Debug exception",
                                 "Double exception",        "Kernel exception",
                                 "Coprocessor exception",   "Interrupt watchdog CPU0",
                                 "Interrupt watchdog CPU1", "Cache error"};
  if (c >= 64 && c < 64 + sizeof(pseudo) / sizeof(pseudo[0])) return pseudo[c - 64];
  switch (c) {
    case 0: return "IllegalInstruction";
    case 2: return "InstructionFetchError";
    case 3: return "LoadStoreError";
    case 6: return "IntegerDivideByZero";
    case 9: return "LoadStoreAlignment";
    case 20: return "InstFetchProhibited";
    case 28: return "LoadProhibited";
    case 29: return "StoreProhibited";
    default: return "Exception";
  }
}

}  // namespace

void crashBegin() {
  if (esp_core_dump_image_check() != ESP_OK) return;
  esp_core_dump_summary_t *s = (esp_core_dump_summary_t *)calloc(1, sizeof(esp_core_dump_summary_t));
  if (!s) return;
  if (esp_core_dump_get_summary(s) == ESP_OK) {
    char b[16];
    g_task = String(s->exc_task).substring(0, 15);
    snprintf(b, sizeof(b), "0x%02x", (unsigned)s->ex_info.exc_cause);
    g_cause = String(causeName(s->ex_info.exc_cause)) + " (" + b + ")";
    snprintf(b, sizeof(b), "%08x", (unsigned)s->exc_pc);
    g_pc = b;
    uint32_t n = s->exc_bt_info.depth > 16 ? 16 : s->exc_bt_info.depth;
    for (uint32_t i = 0; i < n; i++) {
      snprintf(b, sizeof(b), "%08x", (unsigned)s->exc_bt_info.bt[i]);
      if (i) g_bt += " ";
      g_bt += b;
    }
    if (s->exc_bt_info.corrupted) g_bt += " |<-CORRUPTED";
    char sha[17] = {0};
    memcpy(sha, s->app_elf_sha256, 16);
    g_elf = sha;
    g_have = true;
    xlog("last crash: task=%s cause=%s pc=%s elf=%s bt=%s", g_task.c_str(), g_cause.c_str(), g_pc.c_str(),
         g_elf.c_str(), g_bt.c_str());
  }
  free(s);
}

void crashJson(JsonObject parent) {
  if (!g_have) {
    parent["last_crash"] = nullptr;
    return;
  }
  JsonObject o = parent["last_crash"].to<JsonObject>();
  o["task"] = g_task;
  o["cause"] = g_cause;
  o["pc"] = g_pc;
  o["bt"] = g_bt;
  o["elf"] = g_elf;
  // The dump stays in flash until cleared, so say whether it came from the firmware running now.
  char cur[65] = {0};
  esp_app_get_elf_sha256(cur, sizeof(cur));
  o["this_fw"] = g_elf.length() > 0 && strncmp(cur, g_elf.c_str(), g_elf.length()) == 0;
}

bool crashClear() {
  bool ok = esp_core_dump_image_erase() == ESP_OK;
  if (ok) {
    g_have = false;
    g_task = g_cause = g_pc = g_bt = g_elf = "";
  }
  return ok;
}
