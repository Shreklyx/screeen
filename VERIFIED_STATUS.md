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

## Fájlok, közös vágólap, Indítás és BIOS (a 2.2.160 utáni kiadás, 2027. január 1.)

- **Fájlok (Mac és Windows).** A megnyitott géphez tartozó ablakban egymás mellett van a két gép mappája. Másolni húzással, gombbal vagy billentyűvel lehet, mindkét irányba. Látszik a hely, a sebesség, a hátralévő idő és az ellenőrzés. Szünet, folytatás, megszakítás és a hibás elemek újrapróbálása is van. Azonos névnél a program megkérdezi, mi legyen. Megszakadt kapcsolat vagy újraindított app után onnan folytatja, ahol abbamaradt. A végleges név csak egyező SHA-256 után jelenik meg, és semmi nem nyílik meg magától.
- **Mit engedsz.** Az állandóan elérhető gépen a Nézés, az Irányítás és a Fájlátvitel külön kapcsoló. A mappákat és az irányt te választod ki. A fájlátvitel alapból ki van kapcsolva. A kikapcsolás a futó másolást is azonnal leállítja.
- **Közös vágólap (egyelőre a Mac-appban).** Irányításkor a másolás és a beillesztés a két gép között is működik: szöveg, formázott szöveg, kép. A fájlok rendes átvitellel mennek. Csak az az eszköz kapja, amelyik éppen irányít. A kezelőpultban, a profilban és a menüben kikapcsolható. A windowsos appban és a weboldalon ez még nincs kész.
- **Indítás és BIOS (Mac és Windows).** Gépek → a PC „…” menüje → „Indítás és BIOS…”, vagy a kezelőpult gombja. Magán a PC-n a profilban van. Megmutatja, mit tud a gép: ébresztés, bekapcsolás, újraindítás, UEFI menü, BIOS-adatok, Windows előtti kép és billentyűzet, automatikus visszakapcsolódás. Minden sornak saját állapota és rövid oka van. Az ellenőrzés semmit nem kapcsol be.
- **Újraindítás és visszakapcsolódás.** Egyszer kéri, megerősítés után, erőltetés nélkül. A nézőablak nyitva marad, lépésenként mutatja, hol tart, és az első friss képpel visszaadja az asztalt. Új szoba vagy párosítás nem kell hozzá. Az UEFI menübe csak akkor indít távolról, ha megerősíted, hogy a PC-nél van valaki.
- **Javítva.** A megosztó Mac hangállapotának közlése egy már megszűnt értéket olvasott (a 2.2.160-ban még benne van). A leálló vagy újrainduló Windows azonnal elköszön, a másik oldal nem vár hat másodpercet. A kiadás feltöltése a GitHub saját hibája után újra próbálkozik.
- **Tesztek (Apple M4, helyben, a feltöltött forrás tiszta másolatából).** A weboldal és a szerver 378 tesztjéből 377 sikerült, egy kimaradt, hiba nem volt. A C++ szerverrel 60-ból 60. Mind a 63 natív teszt átment. Fájlátvitel két program között 35 ellenőrzés, közös vágólap 62, Indítás és BIOS 79, a Mac-app ablakában végigkövetett újraindítás 25, állandó elérés a Macen 68, a fiók és a gépek a Mac-appban 87, a Windows felülete 56, telefonos irányítás Chrome-ban 31: mind hibátlan. A többi korábbi próba (kép, hang, irányítás, párosítás, meghívó, megosztás) is átment. A windowsos program hiba nélkül lefordul.
- **Nincs kipróbálva.** Valódi Windows-gépen egyik új ablak sem futott még: a Macen kirajzolva, eljátszott géppel próbáltuk. Nem volt valódi újraindítás, UEFI-indítás és ébresztés, valódi rendszervágólap, két valódi gép közötti másolás, sem 20 GiB-os vagy a memóriánál nagyobb fájl (itt 12 GB a szabad hely).
- **Hol ellenőrizheted a PC-det.** Ott, helyben: profil → „Indítás és BIOS”, vagy parancssorból `ScreenShare.exe --machine eredmeny.json`. Mindkettő csak olvas. Amíg ez le nem futott a gépeden, arról, hogy a BIOS-a távolról látható-e, nincs eredmény.

## Teljes képernyő és egyetlen egérmutató (a 2.2.152 utáni kiadás, 2026. december 31.)

- **Egy mutató, a Windows-appban is.** Irányításkor a távoli kép fölött csak a távoli gép mutatója látszik. A sajátod a kép mellett, a chatben és a gombokon megmarad, és az irányítás végén azonnal visszajön, akkor is, ha nem mozdítod az egeret.
- **A szövegkurzor sötét háttéren is látszik.** A Windows a szövegkurzort és az átméretező nyilakat úgy rajzolja, hogy a háttér színét fordítja meg. Ezt eddig feketének vettük, ezért sötét oldalon eltűntek.
- **Pontosan oda kattint, ahová mutatsz.** Eddig a kép közepe felé egy képponttal elcsúszhatott a kattintás, a jobb és az alsó szél utolsó képpontja pedig néha nem volt elérhető. Most a Mac-app, a Windows-app és a weboldal is ugyanazt a képpontot küldi, amelyik a mutató alatt van.
- **A kattintás helye a gombbal együtt érkezik.** Ha a távoli gép egerét közben valaki megmozdította, a kattintásod akkor is oda megy, ahol te állsz.
- **Szándékos visszatérés név szerint.** A Mac-app sávjában a kör alakú gomb mellett ki van írva: „Teljes képernyő”, illetve „Vissza ablakba”. Szűk helyen előbb a térhang, a szoba neve és a csúszka áll félre: 1024 képpont széles képernyőn, nyitott kezelőpulttal is név szerint látszik az „Irányítás folytatása”, a „Teljes képernyő” és a „Kapcsolat bontása”.
- **Visszajönnek a gombok.** Ha a Mac-app ablaka egyszer keskeny volt, a sávból kiesett gombok a szélesítés után sem tértek vissza. Most visszatérnek.
- **Kihúzott billentyűzet.** Ha irányítás közben elveszik a Mac billentyűzete, az app elengedi a távoli gépet, és megjelennek a gombok, így egérrel is vissza lehet lépni. Ehhez nem kell külön engedély.
- **Csak nézéskor semmi nem megy át.** Kattintás, húzás, görgetés, billentyű: egyik sem. A próba minden eseményt megszámol, és a várt szám nulla.

| Ellenőrzés | Állapot | Eredmény |
| --- | --- | --- |
| Teljes képernyő a Mac-appban: 25 be- és kilépés, billentyűkombinációk, egér, görgő, fókuszvesztés, kihúzott billentyűzet (a macOS szerepét a próba játssza) | Sikeres | 118 ellenőrzés, 0 véletlen kilépés, 0 beragadt gomb |
| Kattintás képpontra pontosan a Mac-appban | Sikeres | 966 kattintás, 7 képméret, két kijelzőskála, a sarkok és a fekete sáv is |
| Mutatóformák és helyszámítás (közös kód) | Sikeres | 249 ellenőrzés, memóriahibák keresésével együtt |
| Weboldal és szerver tesztjei | Sikeres | 271-ből 270 sikerült, 1 kimaradt |
| Ugyanezek a C++ szerverrel | Sikeres | 60-ból 60 |
| Natív tesztek a Macen | Sikeres | 46-ból 46 |
| Két program közti próbák és a böngészős próbák Chrome-ban | Sikeres | mind hibátlan, a teljes kör 244 másodperc |
| Régi (2.2.152) és új változat együtt | Sikeres | 12 párosításból 12, UDP-n, közvetítőn és TCP-n, a régi és az új szerverrel is |
| A Windows-app fordítása | Sikeres | hibátlanul lefordul |
| A Windows mutatójának rajzolása és az egy mutató próbája Windowson | Sikeres | a GitHub virtuális Windows-gépén: 16 rajzolási ellenőrzés, és irányításkor a kép fölött nem látszik a saját nyíl. Valódi kijelzőn még nem volt |
| A Mac-app sávja kis képernyőn (1024 × 768) | Sikeres | 105 ellenőrzés, a kis képernyőt a próba játssza; a hibát a GitHub Mac-gépe mutatta meg |
| Mac → Windows nézés, távoli asztal és játék két valódi gép között | Nem futott | ehhez be kell kapcsolni a Windows-gépet |
| Húsz be- és kilépés valódi kijelzőn, egérrel és trackpaddel | Nem futott | elfoglalná a képernyődet, ezért csak veled egyeztetve indul |
| Valóban kihúzott billentyűzet | Nem futott | ugyanazért |

## A Windows gép hangja a nézőnél (a 2.2.152 utáni kiadás, 2026. december 30–31.)

- **Az ok.** A Windows-app 1970 óta számolt idővel bélyegezte a hangcsomagokat. A nézők hangpuffere december 2. óta minden ekkora időt eldobott. A csomag megérkezett, a számláló is mutatta, lejátszva mégsem lett. Így volt ez a Mac-appban, a Windows-appban és a weboldalon is.
- **A javítás mindkét oldalon külön is elég.** Az új néző a régi Windows-megosztót is lejátssza. Az új Windows-megosztó olyan időt küld, amelyet a régi nézők is elfogadnak.
- **Egy második hiba is kijavítva.** Ha a néző gépe egy másodpercnél tovább nem kért hangot (nem volt hangkimenete, elakadt, vagy a böngésző kattintásra várt), a puffer szinte végtelen számolásba kezdett. Az appban ugyanaz a szál viszi a képet is, ezért az is megállhatott.
- **A Windows-megosztó hangja.** Követi az alapértelmezett kimenetet, akkor is, ha megosztás közben váltasz vagy kihúzod. Észreveszi, ha a hang egy másik kimeneten szól, és kiírja, melyiken. Elakadás után magától újraindul. Ha valami nem sikerül, megmondja, melyik lépés és mit tehetsz.
- **A Mac hangkimenete.** Ha hiányzik, foglalt, elakad vagy kihúzod, az app újrapróbálja, és megmondja, mi a baj. A 48 kHz-es hang egy 96 kHz-es kimeneten is jól szól.
- **A Hang sor azt mondja, ami igazolható.** Lejátszás aktív, Néma forrás, Megosztó kikapcsolta, Nincs bejövő hang, Helyileg némítva vagy Lejátszási hiba. Ha nem szól, az utolsó biztosan működő lépést is kiírja. Ugyanez van a Mac-appban, a Windows-appban és a weboldalon. A csomagok száma önmagában már nem számít lejátszásnak.
- **A megosztó elmondja a nézőknek, mi van a hangjával.** Régi változattal is működik: ott az látszik, hogy ezt a másik oldal nem tudja megmondani.
- **Amíg nem frissítesz,** a telepített app és az élő weboldal ugyanúgy néma marad a Windows-gép hangjára.

| Ellenőrzés | Állapot | Eredmény |
| --- | --- | --- |
| A Windows-app hangkódja egy eljátszott Windowson (helyi szimuláció, nem valódi Windows) | Sikeres | minden mintavétel, csatornaszám és bitmélység, foglalt, hiányzó, elakadt és kihúzott kimenet, a megosztónál és a nézőnél is |
| A Mac-app hangkimenete eljátszott kimenetekkel (helyi szimuláció) | Sikeres | 93 ellenőrzés: 48 kHz 96 kHz-es kimeneten, kihúzás, foglalt és elakadt kimenet |
| Hang két program között, a régi Windows-app idejével | Sikeres | FLAC 48 és 96 kHz-es kimeneten, Opus: a bal hang bal oldalt, a jobb jobb oldalt szól |
| A megosztó hangállapota a nézőnél, két program között | Sikeres | minden változás a maga sorrendjében, a később belépő is megkapja |
| Ugyanez Chrome-ban, a hangszórók előtt mérve | Sikeres | a javítás előtti lejátszó ugyanitt teljesen néma |
| A weboldal hangja offline, mintáról mintára (`audio_fixture.py`, külön számolva) | Sikeres | 44,1, 48, 96 és 192 kHz-en minden minta azonos, egy elveszett csomag után is |
| Weboldal és szerver tesztjei | Sikeres | 269-ből 268 sikerült, 1 kimaradt |
| Ugyanezek a C++ szerverrel | Sikeres | 60-ból 60 |
| Natív tesztek a Macen | Sikeres | 45-ből 45 |
| Két program közti próbák és a böngészős próbák Chrome-ban | Sikeres | a telefonos próba egyszer elbukott öt egyszerre futó böngésző mellett, magában háromból háromszor sikerült |
| Régi (2.2.152) és új változat együtt | Sikeres | 12 párosításból 12, UDP-n, közvetítőn és TCP-n, a régi és az új szerverrel is |
| A Windows-app fordítása | Sikeres | hibátlanul lefordul |
| Valódi Windows-gép hangja egy valódi Macen | Nem futott | ehhez be kell kapcsolni a Windows-gépet |
| Bal és jobb próbahang a Windows kiválasztott kimenetén | Nem futott | ugyanazért |
| Hallható hang egy valódi hangszórón | Nem futott | csak a lejátszónak átadott hang volt mérve |

## Irányítás asztali böngészőből (a 2.2.152 utáni kiadás, 2026. december 30. éjjel)

- **Kattintható a távoli tálca.** A weboldal saját kezelősávja a kép alján ült, és láthatatlanul is elvette a kattintást. Irányításkor most a kép alatt van. Teljes képernyőn csak egy kis fül marad fent középen, az egér alatt nyílik ki.
- **Vissza a saját gépedre.** A böngészőben is a bal Ctrl + bal Alt adja vissza az egeret és a billentyűzetet, Macen a bal Control + bal Option, bármelyik sorrendben. Az AltGr és a jobb oldali billentyűk nem.
- **Gyorsbillentyűk.** Az F, S, M, H, C és K egy lenyomásra egyszer kapcsol, nyomva tartva sem ismétlődik, a Windows-appban sem. Ha egy billentyűt már az irányítás kezdete előtt lenyomtál, az nem íródik be a távoli gépen.
- **Egy egérmutató.** A távoli kép fölött a böngésző saját nyila eltűnik, mellette látszik.

| Ellenőrzés | Állapot | Eredmény |
| --- | --- | --- |
| Weboldal és szerver tesztjei | Sikeres | 233-ból 232 sikerült, 1 kimaradt |
| Ugyanezek a C++ szerverrel | Sikeres | 60-ból 60 |
| Natív tesztek a Macen | Sikeres | 39-ből 39 |
| Két program közti próbák és a böngészős próbák Chrome-ban | Sikeres | mind hibátlan, a teljes kör 167 másodperc |
| A Windows-app | Nem futott | hibátlanul lefordul, valódi Windowson nem indult el |
| Safari, Firefox, Windowson futó böngésző | Nem futott | |

## Telefonról irányítás, szövegbevitel, képernyőváltás (a 2.2.152 utáni kiadás, 2026. december 30. este)

- **Telefonról is irányíthatsz.** Egy érintés kattint, két gyors érintés duplán, a hosszú a jobb gomb. Ha a második érintésnél lent marad az ujjad, azzal húzol. Két ujjal görgetsz, széthúzva a képet nagyítod, és ebből soha nem lesz kattintás. Érintőpad módban az ujjad a távoli mutatót viszi.
- **Eszköztár.** Billentyűzet, jobb gomb, húzás, képernyőváltás, némítás, chat, teljes képernyő, a különleges billentyűk (Ctrl, Alt, Shift, Win vagy Cmd, Esc, Tab, Enter, nyilak, F1–F12), Másolás és Beillesztés. Összecsukható, de az Irányítás vége akkor is egy érintés.
- **Fülek alul.** Kis képernyőn a Gépek, a Szobák és a Megosztás alul van, a hüvelykujj alatt. A vezérlők nézés közben a kép alatt vannak, nem rajta.
- **Szöveg szövegként.** Az ékezetes betűk, az emojik, a billentyűzet javításai és a hosszú szövegek egyszer és sorrendben érkeznek meg, akkor is, ha csomagok vesznek el. A távoli gép billentyűzetkiosztása nem számít.
- **Képernyőváltás.** Ha a távoli gépnek több képernyője van, egy gombbal válthatsz. Amíg az új kép nincs itt, a kattintás vár, így nem talál el semmit vaktában.
- **Kijavítva.** Irányítás közben a dupla kattintás a saját ablakodat is teljes képernyőre váltotta. Teljes képernyőn nem látszottak az üzenetek. A weboldal tíz másodperc után feladta az irányítás kérését, pedig a tulajdonosnak hatvan van válaszolni.

| Ellenőrzés | Állapot | Eredmény |
| --- | --- | --- |
| Weboldal és szerver tesztjei | Sikeres | 229-ből 227 sikerült, 2 kimaradt, hiba nem volt |
| Ugyanezek a C++ szerverrel | Sikeres | 60-ból 60 |
| Natív tesztek a Macen | Sikeres | 39-ből 39 |
| Két program közti próbák | Sikeres | 205 ellenőrzés, hiba nélkül |
| Telefonos próba Chrome-ban, telefon méretű és érintésű oldallal | Sikeres | 31 ellenőrzés: sarkok és közép állva, fekve, nagyítva, eltolva, elforgatva, a másik képernyőn és teljes képernyőn |
| A Windows-app fordítása | Sikeres | hibátlanul lefordul |
| A Windows-app futtatása | Nem futott | nincs beállított Windows-tesztgép |
| Valódi Android- vagy iPhone-telefon, valódi billentyűzettel | Nem futott | ehhez a te telefonod kell |
| Safari, Firefox | Nem futott | |
| A telefon mint megosztó | Blokkolt | natív Android- és iOS-program kell hozzá; ezen a Macen nincs Android SDK és Xcode |

## Három fül, saját gépek jóváhagyással, biztonságosabb frissítés (a 2.2.152 utáni kiadás, 2026. december 30.)

- **Három fül: Gépek, Szobák, Megosztás (Mac, Windows és weboldal).** Minden gép egy sor, külön Nézés és Irányítás gombbal. Ha az egyik most nem használható, a sor megmondja, miért, és mi segít. A fiók, az eszközök és a biztonság a profil mögött van. A windowsos felületet eddig csak a Macen, kirajzolva próbáltuk ki, valódi Windowson nem.
- **Teljes képernyő a Macen.** Csak a bal Control + bal Option lép vissza az ablakba. Az F, az Esc és a dupla kattintás nem. A Mac saját egérmutatója nem látszik a távoli kép fölött.
- **Saját gépek párosítás nélkül.** A fiók jóváhagyott eszközei egy kattintással elérik azt a gépet, amelyiken ezt bekapcsolták. Aki csak a jelszót tudja, annak az eszköze jóváhagyásra vár. Az eltávolított eszköz azonnal kiesik, és amit lenyomva tartott, az felenged. A szerverben, a közös programmagban, a weboldalon, a Mac- és a Windows-appban is kész. Az appokban külön kapcsoló, alapból ki van kapcsolva.
- **Mi változik ezzel a bizalomban.** Párosításkor te hasonlítod össze a kódot a két gépen. Párosítás nélkül a szerver listája mondja meg, melyik eszköz a tiéd. Ezért ez gépenként külön kapcsoló, és ha a szerver elhallgat, tíz perc után a gép senkit nem enged be ilyen alapon. A párosított eszközök ettől függetlenül bejutnak.
- **Beírható meghívókód.** Az ideiglenes meghívóhoz kérhető egy tízbetűs kód (például k7x2p-q9m4t). Fiók és link nélkül is elég, és nem keverhető össze a hatjegyű szobakóddal.
- **Állandó szoba törlése.** A kódja és a meghívói is megszűnnek, a nézők megtudják, miért ért véget.
- **Frissítés.** Csak ép, ellenőrzött és elinduló frissítés kerül a helyére. Ha az új változat nem jön fel, az előző visszaáll. A „Naprakész” csak akkor jelenik meg, ha a kiadás tényleg ezt válaszolta.
- **Tesztváltozat.** Külön app, saját névvel, beállításokkal és mappákkal, a kiadott mellett. Nem frissíti magát, és a nyilvános frissítő sem cseréli le.
- **Tesztkép.** Minden képkocka megmondja, melyik ő, ezért képpontonként ellenőrizhető, mi hiányzik, késik vagy más színű.
- **Tesztek.** A szerver és a weboldal 198 tesztjéből 197 sikerült, egy kimaradt, hiba nem volt. A C++ szerverrel 55 tesztből 55. Mind a 34 natív teszt átment. A két program közti próbák mind hibátlanok (párosítás, vezérlés, hang, meghívó, fiók, saját eszközök). Régi és új változat együtt: 12 párosításból 12. Chrome-ban sikerült a belépés, a megosztás, a beírható kód, az irányítás párosítással és párosítás nélkül is. A windowsos app hibátlanul lefordul.
- **Nincs kipróbálva:** a fenti változások valódi Windows-gépen és két valódi gép között, a Mac teljes képernyője valódi kijelzőn (az app ablakában, a macOS szerepét eljátszva igen), valamint a weboldal Safariban, Firefoxban és valódi telefonon.
- **Nyitott.** Az új szerver és weboldal csak akkor él a nyilvános címen, ha ott lefut a `deploy/install.sh`. Addig az új appok a régi szerverrel a korábbi módon működnek.

## Stabilabb kapcsolat, egérgombok és fejlesztői mód (a 2.2.152 utáni kiadás, 2026. december 29.)

- **Egérgombok a böngészőben.** Több gomb egyszerre is helyesen megy át, és minden lenyomás pontosan egyszer. Megszakadt érintéskor minden gomb felenged. A kép melletti fekete sávból nem indul kattintás.
- **Megszakított képernyőválasztás.** Ha a böngésző képernyőválasztóját bezárod, a másik lapon futó megosztás megy tovább. Eddig leállt.
- **Hamis veszteség.** A WebSocketen átvitt képek után az app elveszettnek hitte a csomagokat, és újra kérte őket. Mérve: 30 UDP-, 100 WebSocket-, majd 30 UDP-kép után egyetlen kérés sem ment ki.
- **UDP-relé.** Ha a relé csak az indulás után válik elérhetővé, az app most észreveszi és átvált rá.
- **Szüneteltetés és kiléptetés.** Szünetben a nézők a szobában maradnak. A megosztó külön művelettel minden nézőt kiléptethet, és a kiléptetett eszköz nem jön vissza magától. A weboldalon és a Mac-appban gomb is van hozzá, a windowsosban egyelőre csak a motor tudja. A nyilvános szerver frissítése után használható.
- **Régi és új változat együtt.** Mind a 12 párosítás hibátlan képet adott: régi és új megosztó, régi és új néző, régi és új szerver, közvetlen, relés és WebSocketes úton.
- **Fejlesztői mód (devkit).** Külön eszköz a saját Windows-tesztgéphez, saját MCP-szerverrel a Claude Code-hoz. Nincs benne az appokban, a telepítőben és a weboldalon, és alapból kikapcsolt.
- **Nincs kipróbálva:** a fejlesztői mód valódi Windows-gépen. A Windows-telepítője elkészült, de csak szimulált Windowson futott végig (27 ellenőrzésből 27). A GPU-, hang- és bemeneti próbaprogramjai még készülnek. Eddig a Macen futó szimulációval, saját OpenSSH-kiszolgálóval és valódi Claude Code-dal futott végig.

## A késés útvonalai és az állandó elérés (a 2.2.147 utáni kiadás, 2026. december 24.)

- **Melyik úton megy a kép, a hang és az egér.** A kiadott app a kapcsolódáskor egyszer választott utat, és utána szinte soha nem váltott. Az új végig méri az összes lehetséges utat, és mindig a leggyorsabbat használja.
- **Ha egy út megszakad.** Megváltozott hálózati cím után a kép 0,26 másodperc múlva megy tovább, a közvetlen út elvesztése után 0,28 múlva. A 2.2.147-ben mindkét esetben végleg megállt a kép és az egér. Mérve két valódi végponttal, egy gépen belül, menet közben változó hálózaton.
- **Kábel és Wi-Fi egyszerre.** Az app a gyorsabbat választja, nem azt, amelyik előbb válaszolt. Egy lassú VPN sem előzi meg a helyi hálózatot. Két egyforma út között tíz perc alatt egyszer sem váltott, rossz vonalon fél óra alatt sem (szimulált hálózat).
- **Lassítás a háttérben.** Ha az app ablaka nem látszik, a rendszer lelassítja: a macOS körülbelül 35 másodperc után (0,6 ms helyett 96 ms-ot késik az időzítés), a Windows 11 a kicsinyítés után 5 másodperccel (1 ms helyett 15,8 ms). Távoli irányításkor éppen ez a helyzet. Amíg valaki nézi a gépet, az új app ezt mindkét rendszeren kikapcsolja. A szerveren át, rejtett ablakkal, 60 képpel másodpercenként a késés közepe 5,2 ms-ról 3,2-re csökkent, a leglassabb képeké 13,4-ről 6,4-re.
- **Hol megy el az idő** (a felhasználó Macjén mérve). Az élő szerverig és vissza kábelen 7 ms, Wi-Fin 17–21, a legrosszabb 47. A rögzítéstől a megérkezésig egy gépen belül 1080p-ben 6–8 ms, 4K-ban 12–14. A kész kép kirajzolása teljes képernyőn 8,5 ms, ablakban 5 és 48 ms között, attól függően, mi mozog még a képernyőn. A tévé saját képfeldolgozását az app nem látja.
- **Állandó elérés frissítés után (Mac).** A macOS annak a programnak az ujjlenyomatát jegyzi meg, amelyik a háttérben futó részt indítja, és minden mást leállít. Mostantól ezt egy kicsi, minden verzióban azonos program indítja. A felhasználó Macjén, bekapcsolt védelemmel kipróbálva a macOS a régi megoldást leállította, az újat átengedte. A képernyőfelvétel és a kisegítő hozzáférés engedélye is megmarad (GitHub, macOS 26.7.3 és 27.0.1).
- **A Zeylu megnyitása, amíg a háttérben futó rész megy (Mac).** Eddig nem történt semmi: a macOS a háttérben futó részt vette az appnak. Mostantól az app elindul, vagy előjön a már nyitott ablaka. A 2.2.147-ről frissítve ez egyszer még előfordulhat: ha a frissítés után nem jön vissza az ablak, a menüsori ikonból a „Zeylu megnyitása” indítja el.
- **Tesztek.** A felhasználó Macjén mind a 26 natív teszt, valamint a szerver és a weboldal 110 tesztje átment. A GitHub teljes tesztje mindhárom gépen zöld (Linux, Windows, macOS 26.7.3). A frissítési próba macOS 27.0.1-en is sikerült.
- **Nincs kipróbálva:** az útvonalak két valódi gép között, a windowsos kapcsoló egy valódi Windows 11-es PC-n, valamint a háttérben futó rész egy igazi frissítés után, bekapcsolt macOS-védelemmel.
- **Nyitott.** Nézés közben semmi nem tartja ébren a gépet vagy a kijelzőt. A Windows tálcaikonjának menüjéből nem lehet párosítani: az első párosításhoz ott meg kell nyitni az appot, és Távoli asztal módban megosztást kell indítani.

A csomagban lévő két lefordított app (`macOS`, `Windows`) ennek a változatnak a forrásából készült. A windowsos csak lefordult, ezen a példányon nem indította el senki.

## Új név, javított hang és állandó elérés (2.2.147, kiadva 2026. december 24-én)

- **Új név és kinézet.** A Screen Share új neve Zeylu, új logóval és ikonokkal, az appokban, a telepítőben és a weboldalon is. A fájlok neve a régi maradt, különben a telepített appok nem tudnának frissülni. A Mac ennek ellenére Zeyluként mutatja az appot (magyar, angol és német rendszernyelvvel próbálva).
- **Telepítő (GitHub, valódi Windows-gép).** Egy korábbi változat helyére telepítve a parancsikonok és a telepített programok listája is Zeylura váltott, az eltávolítás után pedig semmi nem maradt.
- **Hang minden beállításnál.** Eddig csak akkor szólt, ha a hangszóró a hang saját ütemében (48 kHz) futott. Más beállításnál az app néma maradt, a weboldal hibát írt. Most 44,1, 96 és 192 kHz-en is szól. Kipróbálva egy 96 kHz-es Macen és Chrome-ban.
- **A hang késése.** Szimulált hálózattal, a valódi lejátszókóddal mérve: kábelen 7,7 ms helyett 6,0. Egy 150 ms-os akadás után eddig végig 153 ms-mal később szólt, most visszaáll 6,0 ms-ra. A két gép órájának eltérése sem növeli többé.
- **Állandó elérés frissítés után (Mac).** A macOS a frissítés után leállította a háttérben futó részt. A 2.2.147-nek ezt magától kellett volna rendbe hoznia, de a felhasználó Macjén nem sikerült: a háttérben futó rész csak azután indult el, hogy az állandó elérést kézzel ki-, majd bekapcsolták. A GitHub Mac-gépén a hiba nem látszott, mert ott a macOS védelme ki van kapcsolva. A végleges javítás a fenti, későbbi kiadásban van.
- **Állandó elérés frissítés után (Windows).** A háttérben futó rész eddig a bekapcsoláskori verzión maradt. Most a Gépeim fülön és egy kérdésben is felajánlja a cserét.
- **Leállás a kulcstartó miatt (Mac).** Az app a jelszavakat a macOS `security` programján keresztül menti. Ha az túl korán kilépett, az egész app leállt. Régi hiba, a 2.2.143-ban is benne van. A GitHub Mac-gépe találta meg. Az új teszt a régi kóddal összeomlik, a javítottal átmegy.
- **Képkésés a weboldalon.** M4-es Macen, helyi szerverrel, 1080p-ben a rögzítéstől a kirajzolásig 12 ms a jellemző, és a képek 95 százaléka 16 ms-on belül megvan. A weboldal nem várakoztat semmit.
- **Teljes teszt a GitHubon.** A kiadott változaton Macen, Windowson és a közös kódon is minden lépés sikeres (Native apps 147), a szerveré és a weboldalé is (Server and website 79).
- **Nincs kipróbálva:** a hang két valódi gép között, az új windowsos hangkezelés valódi hangkártyával, az új kinézet valódi windowsos PC-n, valamint a weboldal Safariban és Firefoxban.

A 2.2.147 forrását a GitHub gépe is lefordította, és ott mindkét app elindult.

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
