#!/bin/sh
# OTA rollback has to actually fire, or a bad update is a USB reflash.
#
# The bootloader is built with CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE and both
# updaters stamp the new slot ESP_OTA_IMG_NEW, so a new image's first boot runs
# in PENDING_VERIFY. The Arduino core confirms that image in initArduino(),
# before setup(), unless the app overrides the weak C symbol
# verifyRollbackLater(). Without the override, an update that crashes in
# setup() or on its first paint is already "good" and boot-loops for ever.
#
# main.cpp cannot link on a laptop, so this reads the sources and asserts the
# pieces that make rollback real are all still there after a merge:
#   - verifyRollbackLater() is overridden, with C linkage, returning true;
#   - something confirms the image once it has proved itself (main loop uptime,
#     deliberate sleep, deliberate restart), and only after setup() finished;
#   - every path that writes the other slot confirms the running image first
#     (esp_ota_begin refuses otherwise, and the raw SD path would overwrite the
#     only image there is to roll back to).
#
#   host-tests/otarollback/run.sh
set -eu
cd "$(dirname "$0")/../.."
python3 - <<'PY'
import re, sys
from pathlib import Path

fails = []
def need(cond, msg):
    if not cond:
        fails.append(msg)

main = Path("src/main.cpp").read_text()
flasher = Path("src/network/FirmwareFlasher.cpp").read_text()
updater = Path("src/network/OtaUpdater.cpp").read_text()
switch_cpp = Path("src/network/OtaBootSwitch.cpp").read_text()

need(re.search(r'extern "C" bool verifyRollbackLater\(\) \{ return true; \}', main),
     'main.cpp must define extern "C" bool verifyRollbackLater() { return true; } '
     '(without C linkage it does not override the weak symbol and initArduino confirms every image)')

need(re.search(r"bool confirmRunningImage\(const char\* why\) \{.*?ESP_OTA_IMG_PENDING_VERIFY.*?"
               r"esp_ota_mark_app_valid_cancel_rollback\(\)", switch_cpp, re.S),
     "OtaBootSwitch.cpp confirmRunningImage() must confirm only a PENDING_VERIFY image")

fn = re.search(r"static void confirmRunningFirmware\(const char\* why\) \{(.*?)\n\}", main, re.S)
need(fn, "main.cpp lost confirmRunningFirmware()")
if fn:
    need("!setupCompleted" in fn.group(1),
         "confirmRunningFirmware() must refuse before setup() finished (SD-card-error boots must stay unconfirmed)")
    need("ota_boot::confirmRunningImage(why)" in fn.group(1),
         "confirmRunningFirmware() must call ota_boot::confirmRunningImage")

need(re.search(r"\n  setupCompleted = true;\n\}", main),
     "setupCompleted = true must be the last statement of setup()")

loop = re.search(r"\nvoid loop\(\) \{(.*?)\n  mappedInputManager\.update\(\);", main, re.S)
need(loop and 'confirmRunningFirmware("uptime")' in loop.group(1),
     "loop() must confirm the image after FIRMWARE_CONFIRM_UPTIME_MS")

sleep = re.search(r"\nvoid enterDeepSleep\(.*?\) \{(.*?)deepSleepInProgress = true;", main, re.S)
need(sleep and 'confirmRunningFirmware("sleep")' in sleep.group(1),
     "enterDeepSleep() must confirm the image before sleeping, or every wake of a new image rolls it back")

for helper in ("static void silentRestartTo(", "void silentRestartToJoinNetwork()",
               "void restartToHomeAfterStorageHandoff()", "void restartToAppAfterStorageHandoff()"):
    body = re.search(re.escape(helper) + r".*?\{(.*?)ESP\.restart\(\);", main, re.S)
    need(body and 'confirmRunningFirmware("restart")' in body.group(1),
         f"{helper} must confirm the image before its ESP.restart()")

fl = re.search(r"Result flashFromSdPath\(.*?\{(.*?)esp_partition_erase_range", flasher, re.S)
need(fl and "ota_boot::confirmRunningImage(" in fl.group(1),
     "flashFromSdPath() must confirm the running image before erasing the other slot")

up = re.search(r"ota_boot::confirmRunningImage\([^)]*\);\s*\n\s*esp_ota_handle_t otaHandle = 0;\s*\n\s*esp_err_t esp_err = esp_ota_begin\(",
               updater)
need(up, "OtaUpdater must confirm the running image right before esp_ota_begin()")

# Any NEW slot writer must be added above; fail loudly if one appears.
writers = []
for p in Path("src").rglob("*.cpp"):
    t = p.read_text(errors="ignore")
    for pat in ("esp_ota_begin(", "Update.begin(", "esp_partition_erase_range("):
        for m in re.finditer(re.escape(pat), t):
            line = t.count("\n", 0, m.start()) + 1
            src_line = t.splitlines()[line - 1]
            if src_line.lstrip().startswith("//"):
                continue
            writers.append(f"{p}:{line}")
known = {"src/network/FirmwareFlasher.cpp", "src/network/OtaUpdater.cpp", "src/network/OtaBootSwitch.cpp"}
unknown = [w for w in writers if w.split(":")[0] not in known]
need(not unknown, "new firmware-slot writer(s) without a rollback review: " + ", ".join(unknown))

if fails:
    for f in fails:
        print("FAIL otarollback ", f)
    sys.exit(1)
print("PASS otarollback  rollback is deferred, confirmed after proof, and every slot writer confirms first")
PY
