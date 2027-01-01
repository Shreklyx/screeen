// What a Windows PC writes of itself as text (common/pc_text.h): a maker's settings, and the events of its log – as they are,
// cut off, and made up.
#include "pc_text.h"

#include <cstdio>
#include <string>

using namespace ss::pctext;

static int checks = 0, failures = 0;
#define CHECK(cond, what)                                                      \
  do {                                                                         \
    ++checks;                                                                  \
    if (!(cond)) ++failures, std::printf("HIBA (%d. sor): %s\n", __LINE__, std::string(what).c_str()); \
  } while (0)

static void settings() {
  std::string name, value;
  auto is = [&](const char* line, const char* n, const char* v) {
    name = value = "";
    const bool ok = lenovo(line, name, value);
    CHECK(ok == (*n != 0) && (!ok || (name == n && value == v)), std::string(line) + " -> " + name + " = " + value);
  };
  is("WakeOnLAN,Primary;[Optional:Primary,Automatic,Disabled][Status:ShowOnly]", "WakeOnLAN", "Primary");
  is("SecureBoot,Enable", "SecureBoot", "Enable");
  is("BootOrder,NVMe0:HDD0:USBCD;[Optional:…]", "BootOrder", "NVMe0:HDD0:USBCD");
  is(" After Power Loss , Last State [Optional:Power On,Power Off]", "After Power Loss", "Last State");
  is("", "", "");
  is(",", "", "");
  is("Name,", "", "");
  is("Name,;[Optional:a]", "", "");
  is("no comma", "", "");
  is(",value", "", "");
  for (const char* good : {"WakeOnLAN", "Secure Boot", "Thunderbolt", "Shared memory", "Fast Boot"}) CHECK(shown(good), good);
  for (const char* bad : {"", "Setup Password", "PowerOnPassword", "HDD PASSWORD", "Asset Tag", "Serial Number", "System UUID", "Ownership Tag", "BitLocker Recovery Key", "Admin Passcode"}) CHECK(!shown(bad), bad);
}

static void events() {
  const std::string xml =
      "<Event xmlns='http://schemas.microsoft.com/win/2004/08/events/event'><System><Provider Name='Microsoft-Windows-Power-Troubleshooter' Guid='{cdc05e28-c449-49c6-b9d2-88cf761644df}'/><EventID>1</EventID>"
      "<TimeCreated SystemTime='2026-12-31T10:20:33.4567890Z'/></System><EventData><Data Name='SleepTime'>2026-12-31T08:00:00.5000000Z</Data><Data Name='WakeTime'>2026-12-31T10:20:30.1230000Z</Data>"
      "<Data Name='TargetState'>4</Data><Data Name='EffectiveState'>5</Data><Data Name='WakeSourceTextLength'>37</Data><Data Name='WakeSourceText'>Intel(R) Ethernet Connection (7) I219-LM</Data><Data Name='WakeTimerOwner'></Data><Data Name='Empty'/>"
      "</EventData></Event>";
  CHECK(data(xml, "WakeSourceText") == "Intel(R) Ethernet Connection (7) I219-LM", data(xml, "WakeSourceText"));
  CHECK(data(xml, "EffectiveState") == "5" && number(data(xml, "EffectiveState")) == 5, "EffectiveState");
  CHECK(data(xml, "WakeTimerOwner").empty() && data(xml, "Empty").empty() && data(xml, "Nothing").empty(), "üres és hiányzó mező");
  CHECK(utc(data(xml, "WakeTime")) == 1798712430123.0, std::to_string(utc(data(xml, "WakeTime"))));
  CHECK(written(xml) > 1798712433456.0 && written(xml) < 1798712433457.0, std::to_string(written(xml)));
  for (size_t n = 0; n < xml.size(); ++n) { // (cut anywhere: no crash, and no time that was not there)
    const std::string part = xml.substr(0, n);
    const double at = written(part);
    CHECK(at == 0 || (at > 1798712400000.0 - 1 && at < 1798712440000.0), "levágva: " + std::to_string(n));
    (void)data(part, "WakeTime"), (void)data(part, "Empty");
  }
  CHECK(utc("1970-01-01T00:00:00Z") == 0 && utc("2026-13-01T00:00:00Z") == 0 && utc("2026-12-32T00:00:00Z") == 0 && utc("holnap") == 0 && utc("") == 0, "nem időpont");
  CHECK(utc("2028-02-29T12:00:00Z") == 1835438400000.0, std::to_string(utc("2028-02-29T12:00:00Z")));
  CHECK(utc("2000-03-01T00:00:00Z") == 951868800000.0, std::to_string(utc("2000-03-01T00:00:00Z")));
  CHECK(number("0x10") == 16 && number("7") == 7 && number("") == -1 && number("x") == -1 && number("-3") == -1, "számok");
}

static void adapters() {
  CHECK(same("Realtek PCIe GbE Family Controller", "Realtek PCIe GbE Family Controller"), "ugyanaz");
  CHECK(same("Realtek PCIe GbE Family Controller #2", "Realtek PCIe GbE Family Controller"), "a második egyforma kártya");
  CHECK(!same("Realtek PCIe GbE Family Controller #2", "Realtek PCIe GbE Family Controller #3"), "két külön kártya");
  CHECK(!same("Realtek PCIe GbE Family Controller", "Intel(R) Wi-Fi 6 AX201 160MHz"), "másik kártya");
  CHECK(!same("", "") && !same("", "X"), "névtelen");
  CHECK(!same("Adapter #x", "Adapter"), "nem sorszám");
}

int main() {
  settings();
  events();
  adapters();
  std::printf("pc_text_test: %d ellenőrzés, %d hiba\n", checks, failures);
  return failures ? 1 : 0;
}
