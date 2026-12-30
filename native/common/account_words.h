// What the account says when it refuses something, the same words on the Mac and on Windows: signed in (what was asked in
// the profile), and at the gate (signing in, a new account).
#pragma once

#include <string>

namespace ss::home {

/** Signed in: why what was asked of the account did not happen. */
inline std::string accountWhy(const std::string& code) {
  return code == "account-auth"   ? "Hibás jelszó."
         : code == "account-code" ? "Hibás kód. Nézd meg újra a hitelesítő alkalmazásban."
         : code == "account-bad"  ? "Az új jelszó legalább 10 karakter legyen."
         : code == "account"      ? "Előbb lépj be a fiókodba."
         : code == "device"       ? "Ezt csak egy már jóváhagyott eszközödön teheted meg."
         : code == "notfound"     ? "Ez már nincs a fiókodban."
         : code == "rate"         ? "Túl sok próbálkozás. Várj egy kicsit, és próbáld újra."
         : code == "offline"      ? "Nem érem el a szervert. Nézd meg az internetkapcsolatot."
         : code == "timeout"      ? "A szerver nem válaszolt. Próbáld újra."
         : code == "storage"      ? "A szerver nem tudta elmenteni. Próbáld újra később."
                                  : "Nem sikerült (" + code + ").";
}

/** At the gate: why nobody is signed in (`registering`: a new account was asked for). */
inline std::string gateWhy(const std::string& code, bool registering) {
  return code == "account-auth"      ? "Hibás felhasználónév vagy jelszó."
         : code == "account-code"    ? "Hibás kód. Nézd meg újra a hitelesítő alkalmazásban."
         : code == "account-exists"  ? "Ez a név már foglalt. Válassz másikat, vagy ha a tiéd, lépj be vele."
         : code == "account-bad"     ? "A név 3–32 jel lehet (kis angol betű, szám, pont, kötőjel, aláhúzás), a jelszó legalább 10 karakter."
         : code == "register-closed" ? "Ezen a szerveren most nem lehet új fiókot létrehozni."
         : code == "rate"            ? (registering ? "Innen most nem hozható létre több fiók. Várj egy kicsit, és próbáld újra."
                                                    : "Túl sok próbálkozás. Várj egy kicsit, és próbáld újra.")
         : code == "offline"         ? "Nem érem el a szervert. Nézd meg az internetkapcsolatot."
         : code == "timeout"         ? "A szerver nem válaszolt. Lehet, hogy még nem tud fiókokat kezelni (frissíteni kell)."
         : code == "storage"         ? "A szerver nem tudta elmenteni. Próbáld újra később."
         : code == "account-full"    ? (registering ? "A szerveren nincs több hely új fióknak." : "A fiókban nincs több hely (túl sok gép vagy belépés).")
                                     : "Nem sikerült (" + code + ").";
}

/** Signed out, though not here: why (`thisOne`: "Ezt a Macet", "Ezt a gépet"). Asked for here: nothing to say. */
inline std::string signedOutWhy(const std::string& reason, const std::string& thisOne) {
  return reason == "expired"          ? "A belépésed lejárt vagy visszavonták. Lépj be újra."
         : reason == "signed-out"     ? "A fiókodból mindenhol kijelentkeztél."
         : reason == "device-removed" ? thisOne + " eltávolították a fiókodból. Ha újra belépsz rajta, egy másik eszközödön jóvá kell hagynod."
                                      : "";
}

}  // namespace ss::home
