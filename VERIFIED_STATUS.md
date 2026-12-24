# Ellenőrzési jegyzőkönyv · 2026. december 23. · 2.2.0

A ZIP gyökerében az INDITAS.txt tartalmazza a fiók létrehozásának, a párosításnak és a Macről történő vezérlésnek a lépéseit, valamint a csak nézésre használható Helyi játék módot. Az eredeti projekt kilenc javítása és a későbbi VHF-csomag hibajavításai a forrásban vannak.

| Ellenőrzés | Eredmény |
| --- | --- |
| Windows x64, LLVM-MinGW | A csomagban lévő program lefordult és linkelődött, a saját forrásokban egyetlen figyelmeztetés nélkül. |
| macOS arm64, CMake Release | A csomagban lévő app lefordult. Mind a 24 natív teszt sikerült, köztük a kezelőpult szövegeié és a Mac ablakáé. |
| Node.js | 110 sikeres, 0 sikertelen, 1 kihagyott. A coturn nem volt telepítve. |
| Párosítás, vezérlés, kapcsolatbontás | Mind a 26 helyi ellenőrzés sikerült. A párosított eszköz 900 mozgása és 301 kontrollerállapota megérkezett, bontáskor nem maradt lenyomott gomb. A további 4 párosítási próba a jóváhagyást, a lejáratot, a kilépést és a képernyőzárolást ellenőrizte. |
| Kép és hang | A 6 hangátviteli ellenőrzés sikerült. A Helyi játék próbájában 229 HEVC-kép és 1997 dekódolt Opus-csomag érkezett. A vezérlést a kliens elutasította. |
| Meghívók és fiókok | A 14 meghívási és a 17 fiókkezelési ellenőrzés sikerült. |
| A Mac-app ablaka egy fiókot kérő szerverrel | Mind a 18 ellenőrzés sikerült: új fiók megosztási jelszó nélkül, foglalt név, hibás jelszó, a fiók másik gépe a Gépeim fülön, párosítás a linkkel, irányítás, és a kijelentkezés, amely mindent lezár. A próba közben az ablak nem látszott. |
| Weboldal Chromiumban | Sikerült a fiók létrehozása, a belépés jelszóval, hitelesítő kóddal és passkeyjel, a megosztás, a nézés, az ideiglenes link, és az, hogy a kijelentkezés leállítja a megosztást. Egy parancssoros megosztót a párosított böngésző irányított: megérkezett 24 mozgás, 2 kattintás, 1 görgetés, a billentyűk és a kontroller állapota, a végén semmi nem maradt lenyomva. A nem párosított böngészőt és a másik fiókot a rendszer elutasította. |
| GitHub, valódi Windows-gép | Az ugyanebből a forrásból fordított app elindult, képpontra pontosan megosztotta a képernyőt, és 674 képet fogadott. Egyszerre hat néző is kapott képet. Mind a 2005 beviteli esemény megérkezett mindhárom terhelés alatt. A felület mind a 25 ellenőrzése sikerült, köztük a kapu, a Gépeim, a kezelőpult, a váltás és a csevegés. Az állandó elérés szolgáltatása települt, összeomlás után visszajött, a telepítő elkészült. A gépen nincs H.265-kódoló, ezért ott ez a próba kimaradt. |
| GitHub, valódi Mac-gép | Az app képet és hangot osztott meg, H.265-tel is, és 253 képet fogadott. Egyszerre hat néző is kapott képet. Az állandóan elérhető, vezérelt Mac mind a 205 beviteli eseményt megkapta, és a szerver újraindítása után ugyanabban a szobában volt elérhető. |
| GitHub, C++ szerver | Mind a 42 szerverteszt sikerült, és ugyanazok a vezérlési, hang-, meghívási és fiókellenőrzések is, mint a Node.js-szerverrel. |
| Kísérleti USB-források | 10 Python-teszt és a szimulált USB-végpontokkal futó C-teszt sikerült. |

A tesztek szintetikus képet, hangot és beviteli adatokat használtak. Két valódi gép között, valódi egérrel, érintőpaddal vagy kontrollerrel ez a változat nem volt kipróbálva. Az új felületet eddig tesztek nyitották meg és rajzolták ki, ember még nem használta. Nem volt próba a nyilvános szerverrel, Safariban, Firefoxban vagy valódi telefonon, és az egyes játékok kompatibilitása is ellenőrizetlen. A csomagban lévő, helyben fordított Windows-programot senki nem indította el. A különálló WDK- és RP2040-forrásokból nem készült telepíthető illesztőprogram vagy firmware.

## Új név, javított hang és állandó elérés (2.2.147, kiadva 2026. december 24-én)

- **Új név és kinézet.** A Screen Share új neve Zeylu, új logóval és ikonokkal, az appokban, a telepítőben és a weboldalon is. A fájlok neve a régi maradt, különben a telepített appok nem tudnának frissülni. A Mac ennek ellenére Zeyluként mutatja az appot (magyar, angol és német rendszernyelvvel próbálva).
- **Telepítő (GitHub, valódi Windows-gép).** Egy korábbi változat helyére telepítve a parancsikonok és a telepített programok listája is Zeylura váltott, az eltávolítás után pedig semmi nem maradt.
- **Hang minden beállításnál.** Eddig csak akkor szólt, ha a hangszóró a hang saját ütemében (48 kHz) futott. Más beállításnál az app néma maradt, a weboldal hibát írt. Most 44,1, 96 és 192 kHz-en is szól. Kipróbálva egy 96 kHz-es Macen és Chrome-ban.
- **A hang késése.** Szimulált hálózattal, a valódi lejátszókóddal mérve: kábelen 7,7 ms helyett 6,0. Egy 150 ms-os akadás után eddig végig 153 ms-mal később szólt, most visszaáll 6,0 ms-ra. A két gép órájának eltérése sem növeli többé.
- **Állandó elérés frissítés után (Mac).** A macOS a frissítés után leállította a háttérben futó részt. Az app most minden új verziónál újra bejegyzi magát. A GitHub Mac-gépén a frissített változat elindult, de azon a gépen a macOS védelme ki van kapcsolva, ezért maga az elutasítás ott nem próbálható ki.
- **Állandó elérés frissítés után (Windows).** A háttérben futó rész eddig a bekapcsoláskori verzión maradt. Most a Gépeim fülön és egy kérdésben is felajánlja a cserét.
- **Leállás a kulcstartó miatt (Mac).** Az app a jelszavakat a macOS `security` programján keresztül menti. Ha az túl korán kilépett, az egész app leállt. Régi hiba, a 2.2.143-ban is benne van. A GitHub Mac-gépe találta meg. Az új teszt a régi kóddal összeomlik, a javítottal átmegy.
- **Képkésés a weboldalon.** M4-es Macen, helyi szerverrel, 1080p-ben a rögzítéstől a kirajzolásig 12 ms a jellemző, és a képek 95 százaléka 16 ms-on belül megvan. A weboldal nem várakoztat semmit.
- **Teljes teszt a GitHubon.** A kiadott változaton Macen, Windowson és a közös kódon is minden lépés sikeres (Native apps 147), a szerveré és a weboldalé is (Server and website 79).
- **Nincs kipróbálva:** a hang két valódi gép között, az új windowsos hangkezelés valódi hangkártyával, az új kinézet valódi windowsos PC-n, a weboldal Safariban és Firefoxban, valamint hogy a javított Mac-appot a bekapcsolt védelem sem állítja le.

A csomagban lévő két lefordított app (`macOS`, `Windows`) ebből a forrásból készült. A windowsos csak lefordult, ezen a példányon nem indította el senki. Ugyanezt a forrást a GitHub gépe is lefordította, és ott elindult.

## Kisebb késés (a 2.2.0 csomag után, 2026. december 20.)

- **A küldő nem várakoztatja a kész képet.** Eddig egyetlen késő kép az összes utána jövőt megvárakoztatta. Szimulációval számolva ez Windowson átlagosan 8,5 ms volt, valódi PC-n nem mértük. A Mac kódolója a gyorsabb módjában megy.
- **Álló kép után is azonnal teljes sebesség.** Eddig a néző a mozdulatlan képernyőt torlódásnak vette, ezért a bitráta a legkisebbre esett, és utána másodpercekig akadozott.
- **Nincs több óra szerinti teljes kép.** Kétmásodpercenként egy tízszer akkora kép ment, és lassú vonalon minden mögötte várt. Most csak kérésre megy.
- **Mérve egy M4-es Macen, a rögzítéstől a nézőig:** 1080p-ben 8–20 ms helyett 6–8, 4K-ban 33 ms és 48 kép/mp helyett 12–14 ms és 60 kép/mp.
- **GitHub Mac-gépén, valódi képernyővel:** a képek 95 százaléka 27 ms helyett 17, illetve 23 ms-on belül ért a nézőhöz (két próba), és 8 másodperc alatt 175 helyett 242, illetve 232 kép ment át.
- **Nincs kipróbálva:** a H.265-ös megosztás valódi windowsos PC-ről. A GitHub Windows-gépében nincs hozzá kódoló, ott az új ütemezés csak a veszteségmentes képpel futott.
- **Kezelőpult.** Szól, ha a kép ablakban késik, és teljes képernyőn gyorsabb lehet.
- **Ára.** 4K-ban egy apró betűs, álló oldal kevésbé lesz éles, mint eddig (39,3 dB, eddig négy másodperc után 45,4). 1080p-ben fél másodperc alatt éles, eddig három kellett hozzá. Gyenge vonalon (5 Mbit/s) élesebb, mint eddig, erősebb vonalon (12 Mbit/s) négy másodperc után egy hajszállal kevésbé (41,2 és 42,4 dB).

## Új a 2.2.0-ban

- **Fiók a megosztási jelszó helyett.** Megosztáshoz, nézéshez és irányításhoz be kell lépni. Az új fiókhoz egy név és egy legalább 10 karakteres jelszó kell. Egy címről óránként 5 új fiók hozható létre, a szerveren összesen 500 lehet. A REGISTRATION=closed beállítás lezárja a regisztrációt.
- **Kapu.** Belépés előtt az appok és a weboldal csak a fiókot és az ideiglenes nézést mutatják. Aki ideiglenes linkkel jön, csak nézhet.
- **Gépeim.** A fiók gépei egy helyen látszanak, innen indul a nézés és az irányítás. Az első irányítás előtt párosítani kell a két gépet, a másik gép teljes linkjével.
- **Kezelőpult (Mac és Windows).** Megmutatja, melyik gépet irányítod, hová megy az egér, a billentyűzet és a kontroller, és mikor, miért kapcsolt vissza minden. Innen lehet visszaváltani, kilépni a szobából és az appból is. A szövegeket mindkét app a control_panel.h fájlból veszi.
- **Javítások a Windows-appban.** Nézés közben nem lehetett a csevegésbe írni, az Enter és az Escape elveszett, a meghívók menüje nem nyílt meg, a dupla kattintás irányítás közben is teljes képernyőre váltott, és a szövegmezők a kérdések fölött is látszottak.
- **Feliratok a kép fölött (Windows).** A váltást jelző felirat és az új csevegőüzenet a helyével együtt, egy lépésben jelenik meg. Korábban külön lettek kirajzolva, és a próbákban néha csak egy fekete doboz látszott a helyükön.
- **Javítás a Mac-appban.** A kulcstartó olvasása közben más események is lefutottak, és megzavarhatták a csatlakozást. A hiba „Nincs ilyen szoba” üzenetként jelent meg.
- **Javítás a weboldalon.** Elfektetett telefonon az első kép előtt semmi nem látszott.

**A nyilvános szervert külön kell frissíteni** (deploy/install.sh). Amíg ott a régi változat fut, az új fiókhoz a korábbi megosztási jelszó kell. Aki azt nem ismeri, addig csak ideiglenes linkkel nézhet.

## Javítások a 2.1.0-ban

- **Kattintás a képre (Mac).** Az elhalványult állapotszöveg és a chatértesítés elnyelte a kattintást a kép közepén, ezért az irányítás nem indult el. A mac_picture_click_test az eredeti kódon elbukik, a javítotton átmegy.
- **Az ablak saját gombjai (Mac).** Megadott irányítási jog mellett a kép fölött látszó bezáró gomb is az irányítást indította el. Most az ablaké a kattintás, amíg a gomb látszik.
- **Chatértesítés (Mac).** A szöveg helye nullára zsugorodott, csak egy üres buborék látszott. Most a teljes üzenet megjelenik.
- **Verziószám.** A saját fordítás 2.0.0 volt, ezért a kiadott 2.0.x frissítésnek számított, és lecserélte volna. Az új szám 2.1.0, a CI 2.1.x számot ad.
- **Helyi egér elsőbbsége érintőpaddal (Windows).** A Windows a precíziós érintőpad eseményeinél nem ad meg eszközt, ezért a kattintása nem vette vissza az irányítást. A local_mouse_test ellenőrzi, hogy a távoli kattintás ilyenkor sem számít helyinek. Más program által szimulált kattintás érintőpados gépen helyinek számíthat.
- **Párosítási kérdés.** Lejárat, kilépés vagy képernyőzárolás után a kérdés a képernyőn maradt, és Windowson az Enter jóváhagyásnak számított. A motor most visszavonja a kérdést, a helyén értesítés jelenik meg, igent pedig csak a gombbal lehet mondani. Ellenőrzi a pairing_session.sh és a mac_pairing_alert_test.
- **Leírások.** A párosított eszköz külön kérdés nélkül kapja meg az irányítást. A leírások eddig jóváhagyást ígértek.

## Beolvasztva az esport ágból

- **Irányítás böngészőből.** A weboldal a párosított eszköz kulcsával kér irányítást, és egeret, billentyűzetet, kontrollert küld. Csak a szerver frissítése után érhető el. A rendszer saját billentyűit a böngésző nem kapja meg.
- **Játékkontrollerek.** A Windows (XInput) és a Mac (GameController) app beolvassa őket, de csak olyan gépnek küldi, amelyik virtuális kontrollert jelez. Valódi kontrollerrel senki nem próbálta.
- **Screeen Virtual Input meghajtó.** Csak forráskód. Nem volt lefordítva, aláírva vagy betöltve, ezért kontroller ma egyetlen gépre sem jut át. Nélküle a bevitel továbbra is a SendInput függvényen megy.

A két ág együttes működéséhez ezek a javítások is kellettek:

- Az irányítás végén a kontroller nyomva tartott gombjai és karjai is felengednek (Windows, Mac). A mac_capture_devices_test a javítás nélkül elbukik. A windowsos megfelelőjét csak a fordító ellenőrizte.
- A saját virtuális egerünk kattintása nem számít helyi kattintásnak, ezért a Helyi egér elsőbbsége nem venné vissza tőle az irányítást.
- Windowson a kontroller olvasása csak a befogás sikeres indulása után kezdődik.
- A weboldal érthető szöveget ad, ha az irányítási kérés lejárt, már van egy függőben, vagy a Macen hiányzik az engedély.

## Egérkezelés ebben a kiadásban

- A Mac nézőjén az **Egér** menüben egy konkrét HID-egér választható. Az automatikus mód az alapérték. A kiválasztott eszköz hiánya esetén a kliens új választást kér. A Windows a távoli mozgást továbbra is szoftveresen, a SendInput függvénnyel kezeli.
- A Windows-eszközlistából megosztás előtt 30 másodperces, előtérben működő egérpróba indítható. A megosztó külön bekapcsolhatja a helyi kattintásra történő visszavételt. A program ehhez kizárólag az aktív távoli vezérlés alatt kér háttérbeli egérértesítést.
- A local_mouse_test szimulált adatokkal ellenőrzi a több egeret, a gombokat, a görgetést, a forrásváltást, az ismeretlen vagy eltávolított eszköz kezelését és a saját kattintások kiszűrését. A valódi Windows-eseménykezelést és a grafikus felületeket még ki kell próbálni. A hid_stream_test a kísérleti jelentéskódolót csak memóriában teszteli.
- A párosítási kérelmekhez külön jóváhagyás tartozik. A lejárat vagy leválás után érkező válasz nem érvényes. A már párosított eszköz vezérléséhez nem kell újabb jóváhagyás.

## További változtatások

- A fizikai Mac-eszközök HID-állapota eszközönként külön követhető. A nyers adatforrás kihúzásakor a kliens felengedi a gombokat. A Windows az Eszközlista nézetben mutatja a csatlakozó helyi egereket és billentyűzeteket.
- Az első időbélyeg hiánya nem okoz beviteli adatvesztést. Elveszett végső jóváhagyás után a kliens korlátozottan, ugyanazzal az azonosítóval kérdezi le a döntést.
- A Helyi játék mód nézői jogosultságú szobát használ. A Távoli játék mód a párosított eszköz vezérlését támogatja.
- A böngészős Hz-mérés időkorlátot kapott, és a gyors kijelzőket is kezeli.
- A kísérleti modulokban javult a gombok leképezése, a teljes állapot felengedése, a soros időtúllépés és a foglalt USB-végpontok kezelése. A VHF-forrás beállítja az automatikus eszköznevet a biztonsági leíró előtt.
