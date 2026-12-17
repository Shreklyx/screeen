# Ellenőrzési jegyzőkönyv · 2026. december 16.

A ZIP gyökerében az INDITAS.txt tartalmazza a Macről történő vezérlés és a csak nézésre használható Helyi játék mód lépéseit. Az eredeti projekt kilenc javítása és a későbbi VHF-csomag hibajavításai a forrásban vannak.

| Ellenőrzés | Eredmény |
| --- | --- |
| Windows x64, LLVM-MinGW | A grafikus kliens lefordult és linkelődött. Az eszközlista tesztje szimulált Windows API-val futott. |
| macOS arm64, CMake Release | A grafikus kliens lefordult. Mind a 19 natív teszt sikerült, a többeszközös HID-kezelés és a felengedés próbája is. |
| Node.js | 99 sikeres, 0 sikertelen, 1 kihagyott. A coturn nem volt telepítve. |
| Párosítás, vezérlés, kapcsolatbontás | Mind a 24 helyi ellenőrzés sikerült. A párosított eszköz 900 mozgása megérkezett, bontáskor nem maradt lenyomott gomb. |
| Több párosítási kérés | Sikeres jóváhagyási, lejárati és kilépési próbák két nézővel. |
| Kép és hang | A 6 hangátviteli ellenőrzés sikerült. A Helyi játék próbájában 225 HEVC-kép és 1996 dekódolt Opus-csomag érkezett. A vezérlést a kliens elutasította. |
| Kísérleti USB-források | 10 Python-teszt és a szimulált USB-végpontokkal futó C-teszt sikerült. |

A tesztek szintetikus képet, hangot és beviteli adatokat használtak. A tényleges Windows-futtatás, a valódi perifériák, a két gép közötti hálózat, a nyilvános szerver és az egyes játékok kompatibilitása ellenőrizetlen. A különálló WDK- és RP2040-forrásokból nem készült telepíthető illesztőprogram vagy firmware.

## Egérkezelés ebben a kiadásban

- A Mac nézőjén az **Egér** menüben egy konkrét HID-egér választható. Az automatikus mód az alapérték. A kiválasztott eszköz hiánya esetén a kliens új választást kér. A Windows a távoli mozgást továbbra is szoftveresen, a SendInput függvénnyel kezeli.
- A Windows-eszközlistából megosztás előtt 30 másodperces, előtérben működő egérpróba indítható. A megosztó külön bekapcsolhatja a helyi kattintásra történő visszavételt. A program ehhez kizárólag az aktív távoli vezérlés alatt kér háttérbeli egérértesítést.
- A local_mouse_test szimulált adatokkal ellenőrzi a több egeret, a gombokat, a görgetést, a forrásváltást, az ismeretlen vagy eltávolított eszköz kezelését és a saját kattintások kiszűrését. A valódi Windows-eseménykezelést és a grafikus felületeket még ki kell próbálni. A hid_stream_test a kísérleti jelentéskódolót csak memóriában teszteli.
- A párosítási kérelmekhez külön jóváhagyás tartozik. A lejárat vagy leválás után érkező válasz nem érvényes.

## További változtatások

- A fizikai Mac-eszközök HID-állapota eszközönként külön követhető. A nyers adatforrás kihúzásakor a kliens felengedi a gombokat. A Windows az Eszközlista nézetben mutatja a csatlakozó helyi egereket és billentyűzeteket.
- Az első időbélyeg hiánya nem okoz beviteli adatvesztést. Elveszett végső jóváhagyás után a kliens korlátozottan, ugyanazzal az azonosítóval kérdezi le a döntést.
- A Helyi játék mód nézői jogosultságú szobát használ. A Távoli játék mód a párosított eszköz vezérlését támogatja.
- A böngészős Hz-mérés időkorlátot kapott, és a gyors kijelzőket is kezeli.
- A kísérleti modulokban javult a gombok leképezése, a teljes állapot felengedése, a soros időtúllépés és a foglalt USB-végpontok kezelése. A VHF-forrás beállítja az automatikus eszköznevet a biztonsági leíró előtt.
