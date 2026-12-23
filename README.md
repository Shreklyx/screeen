# Zeylu – képernyőmegosztás hanggal

<img src="Zeylu/app-icon.png" alt="Zeylu" width="80" height="80">

A Zeylu korábbi neve Screen Share volt. A fájlok neve és a frissítés útja a régi maradt, ezért a telepített appok a szokásos frissítéssel átállnak az új névre és ikonra. A logó fájljai a [Zeylu](Zeylu/) mappában vannak.

A **Távoli játék** móddal párosított Macről vezérelheted a Windows-gépet. A **Helyi játék** mód a Windowsnál hagyja az irányítást. Mindkét mód támogatja a kis késleltetésű Opus hangot. Lásd a [teszteredményeket](VERIFIED_STATUS.md) és a ZIP-ben az INDITAS.txt fájlt.

A Macen a **Távoli játék → Egér** menüben választhatsz helyi egeret. A Windowsban megosztás előtt az **Eszközlista → Próba indítása** mutatja, melyik egér küld jelet. A távoli mozgás a Windows SendInput függvényén át érkezik. A Windowsra kötött egér saját bemenetét a fizikai eszköz adja.

A Zeylu saját szerveren fut. Böngészőből, Windowsról és Macről oszthatsz meg képernyőt. A megosztáshoz, a nézéshez és a saját gépeid irányításához fiók kell. Fiók nélkül csak az nézhet, akinek a megosztó **ideiglenes nézésre** szóló linket küld. A szobában beszélgetni is lehet.

Ez a verzió **H.265 (HEVC) videót és veszteségmentesen kódolt hangot** használ. Kiadás előtt érdemes a tényleges eszközökön kipróbálni a megosztást és a lejátszást. A korábbi mérések körülményeit a [kiadási tesztjegyzőkönyv](RELEASE_VALIDATION.md) részletezi.

## Megosztás és nézés

1. Nyisd meg az appot, vagy a weboldalt HTTPS-en, helyi teszthez a `localhost` címen. Hozz létre **fiókot**, vagy lépj be. Belépés előtt az app és a weboldal is csak ezt a képernyőt és az ideiglenes nézést mutatja.
2. Kattints a **Képernyő megosztása** gombra. Válaszd ki a forrást, és ha a böngésző felajánlja, engedélyezd a lap vagy a rendszer hangjának megosztását.
3. Akinek van fiókja, annak küldd el a szoba teljes linkjét. A **Nézés** mezőjébe a link vagy a hatkarakteres szobakód is beírható. Akinek nincs, annak az **Ideiglenes nézés** gombbal készíts linket. Ez a beállított idő után magától lejár, és bármikor visszavonhatod. Távoli vezérlésű szobába nem készíthető.
4. A néző az **S** billentyűvel nyithatja meg a statisztikát. Az **F** a teljes képernyőt, az **M** a némítást, a **C** a csevegést, a **H** a fejhallgatós térhatást kapcsolja.

### A saját gépeid irányítása

1. Mindkét gépen lépj be **ugyanabba a fiókba**. A gépek a **Gépeim** lapon jelennek meg.
2. Azon a gépen, amelyiket irányítani szeretnéd, kapcsold be az **Állandó elérést**, vagy indíts megosztást **Távoli asztal** vagy **Távoli játék** módban. Mac csak állandó eléréssel irányítható, és ehhez a Kisegítő hozzáférés engedélye is kell.
3. A másik gépen a **Gépeim** lapon nyomd meg az **Irányítás** gombot. Ugyanez a weboldalról is működik.
4. Az első alkalommal a két gépet párosítani kell. Az app ehhez a szoba **teljes linkjét** kéri, a szobakód nem elég. Windowson az **Eszköz párosítása**, majd a **Link másolása** gomb adja meg. Macen a menüsor Zeylu ikonja alatt az **Eszköz párosítása…** pont másolja ki. A párosítást a másik gépen kell jóváhagyni, ha mindkét képernyőn ugyanaz a kód áll.

Macen az app ikonja a menüsorban is ott van. Innen előhozhatod az ablakot, újat nyithatsz, vagy kiléphetsz. Ha az állandó elérés be van kapcsolva, az ikon alatt annak a menüje nyílik, benne a párosítással.

Az app frissítése után az állandó elérésnek is az új verzióra kell váltania. Macen ezt az app magától elintézi, amikor elindul. Windowson egyszer rákérdez, és a **Gépeim** lapon a **Frissítés** gomb is ott marad, amíg a régi fut. A cseréhez a Windows rendszergazdai engedélyt kér, ezt a gép előtt ülve lehet megadni.

A Windows- és a Mac-appban a kép mellett **Kezelőpult** nyitható, irányításnál magától nyitva van. Megmutatja, hogy most melyik gépet irányítod, hová megy az egér, a billentyűzet és a kontroller, van-e kép és hang, és miért kapcsolt ki az irányítás. A naplója minden váltást időponttal jegyez fel. Innen visszatérhetsz a saját gépedre, kiléphetsz a szobából vagy az egész appból. A **K** billentyű nyitja és zárja, Macen a **⌘K**.

### Melyik eszközzel?

| Kliens | Feltételek és korlátok |
| --- | --- |
| Böngésző | WebAssembly és a megfelelő HEVC-profil WebCodecs-támogatása kell. Megosztáshoz kódoló, nézéshez dekódoló szükséges. Ezek elérhetősége ugyanazon a gépen is eltérhet. Telefonon elsősorban nézésre használd. |
| Windows, natív alkalmazás | A képrögzítés DXGI-t, a kódolás NVENC-et vagy Media Foundationt használ. HDR-es kijelző megosztásához kapcsold ki a Windows HDR módját. A WASAPI rendszerhang 5.1 vagy 7.1 csatornás is lehet, ha a kimenet így van beállítva. |
| Apple Silicon Mac, natív alkalmazás | A célrendszer macOS 12.3 vagy újabb. A ScreenCaptureKit rögzít, a VideoToolbox kezeli a HEVC-t, a Metal jeleníti meg a képet. A rendszerhanghoz macOS 13 vagy újabb kell. A hangot 48 kHz-es sztereóban veszi fel, bármire van állítva a Mac hangkimenete. Engedélyezd a képernyő és a rendszerhang rögzítését az adatvédelmi beállításokban, majd szükség esetén indítsd újra az alkalmazást. |

A natív kliensekben a szerver és a meghívók alapértelmezett címe `mozizas.hu`. Saját domainhez a böngészős kliens közvetlenül használható. Saját asztali kiadás előtt ellenőrizd a címeket és a frissítések forrását is a [Windows](native/windows/main.cpp) és a [Mac](native/mac/main_mac.mm) kódjában. A közzétett telepítők verziója eltérhet ettől a forrásfától.

### Kép, hang és késés

- **Kép.** A HEVC Main alapbeállítás SDR, veszteséges tömörítéssel. A régi SLP1/SLP2 kód megmaradt a forrásban és a tesztekben. A jelenlegi kliensek HEVC-t igényelnek, és inkompatibilis profil esetén jelzik a hibát.
- **HDR.** A `SCREEEN_HDR_PQ=1` környezeti változóval macOS 15-től, megfelelő hardveren kipróbálható a Main10/PQ rögzítés. A böngészős néző külön vizsgálja a Main10 dekódolását. A helyes HDR-megjelenítést a teljes útvonalon, a kijelzővel együtt kell ellenőrizni.
- **Sebesség.** A 4K és a 120 FPS választható célérték. A hálózati keret adatfolyamonként legfeljebb **3 Gbit/s**, a HEVC-kódoló célbitrátájának felső határa **800 Mbit/s**. A hardver és a torlódás ennél alacsonyabb értéket is indokolhat. Több néző forgalma összeadódik.
- **Kisebb késés.** Nézd a képet teljes képernyőn (**F**): ablakban a rendszer ablakkezelője egyes kijelzőkön további 30–40 ms-ot tesz hozzá. Nagyobb frissítésű kijelző és vezetékes hálózat is segít. Nulla nem lehet: a képet rögzíteni, tömöríteni, átküldeni és kirajzolni kell, és egy 60 Hz-es kijelző csak 16,7 ms-onként vált képet.
- **Akadozás.** Nézd meg a képkockaszámot, a kihagyásokat és a kapcsolat útvonalát. Próbálj vezetékes hálózatot, kisebb bitrátát, felbontást vagy képkockaszámot. A kliens korlátozza a sorban váró képek számát, és szükség esetén új kulcsképet kér. A hálózati statisztika csak becslést ad a késésre. A kijelző és a hangkimenet további késést okozhat.
- **Hang.** A 48 kHz-en, 24 biten pontosan ábrázolható mintákat FLAC, a többit nyers 32 bites lebegőpontos PCM viszi át. A pontosság a rögzített mintákra vonatkozik. A csomagvesztés, az operációs rendszer hangkeverője és a lejátszás beállításai befolyásolják, mit hallasz.
- **Ha nincs hang**, először nézd meg a megosztó szintjelzőjét. Böngészőben próbáld egyetlen lap hangját megosztani, vagy használd a natív alkalmazást. A néző hangszórója bármilyen mintavételű lehet, és kevesebb csatornára is lekever. Többcsatornás, 48 kHz-es forráshoz sztereó fejhallgatón próbáld a térhatást.

## Kapcsolat és hozzáférés

Két asztali kliens közvetlenül is kommunikálhat UDP-n. Ha ez nem sikerül, szerveres relé, TURN vagy WebSocket segíthet. Böngésző esetén a titkosított média a szerver `/direct` WebSocket-kapcsolatán halad át. A szerver továbbítja a csomagokat, átkódolás nélkül. A kapcsolatfelépítés és a szobakezelés a `/ws` végponton történik. A rendszer saját átviteli protokollt használ, WebRTC nélkül.

- A teljes meghívó `#` utáni része a szobakód mellett kulcsot is tartalmaz. Ezzel a felek ellenőrizhetik a kulcs ismeretét. A puszta kóddal ez az ellenőrzés kimarad. A linket bizalmasan kezeld: akinek fiókja van a szerveren, az a szobakóddal is beléphet egy nézős szobába. Ha ezt nem szeretnéd, kapcsold be, hogy csak ideiglenes meghívóval lehessen belépni.
- A média titkosítása saját implementációt használ X25519-alapú kulcscserével. A böngésző a webhelyről betöltött kódot futtatja, ezért a kiszolgáló megbízhatósága is számít. A kriptográfiai tesztek mellett független biztonsági felülvizsgálat is indokolt.
- A szerver látja a szoba adatait és a csevegést. A legutóbbi 50 üzenetet a memóriában tartja az újonnan érkezőknek. A fiókok jelszavából sózott scrypt-kivonat kerül a szerver fiókfájljába. A böngésző helyben megjegyezheti a belépést, a meghívókat és a megosztói hozzáférést. Közös gépen használj elkülönített profilt.

## Szobák és újraindítás

| Helyzet | Mi történik? |
| --- | --- |
| Megszakad a megosztó kapcsolata | Az ideiglenes szoba tíz percig vár a visszatérésére. |
| Újraindul a szerver, és van tartós `DATA_DIR` | A mentett ideiglenes szoba megosztója az indulás után tíz percen belül visszatérhet a saját tokenjével. Addig a nézők számára a szoba nem érhető el. |
| Állandó szoba | Megmarad akkor is, ha a megosztó távozik. Létrehozásához írható, tartós `DATA_DIR` kell. |
| A szerver végleg törli a szobát | A régi megosztói token többé nem nyitja újra. Az állandó szoba elhagyása önmagában nem törli a szobát. |
| Nincs `DATA_DIR` | Csak memóriában élő ideiglenes szobák használhatók. Újraindításkor elvesznek. |

A megosztói token önmagában is jogosít a szoba folytatására, a fiók jelszavának cseréje után is. Ha tárolási hibát kapsz, ellenőrizd a szabad helyet, a könyvtár jogosultságait és a naplót. Sikertelen jelszócsere esetén a korábbi hozzáférés marad érvényben.

### Frissítés a 2-es szobaformátumra

1. Állítsd le a szobafájl írását, és készíts védett, visszaállítható mentést a teljes adatkönyvtárról, a `.env` fájlról és az aláírókulcsról (`room-secret` vagy külön megadott `ROOM_SECRET`). A Compose alapbeállításában az `app_data` kötet tartalmazza a `/data` könyvtárat.
2. Az új Node.js- és C++-szerver ugyanazt a 2-es `rooms.json` formátumot használja. Egyszerre egy szerver írjon a könyvtárba. Régi verziót ne indíts az új fájllal. Visszaálláskor az összetartozó mentést és verziót használd. Egy korábbi mentés visszahozhat időközben visszavont hozzáféréseket.
3. Az érvényes régi fájlban szereplő állandó szobák ugyanazzal az aláírókulccsal megtartják a tokenjüket. A korábban csak memóriában tárolt ideiglenes szobákhoz indíts új megosztást, és küldj új meghívót.
4. Frissítés után ellenőrizd a visszacsatlakozást és a fiókos belépést újraindítás után is. Sérült szobafájlnál állíts helyre ellenőrzött mentést. A régi weboldalt töltsd újra, és mindkét végponton használj HEVC-kompatibilis klienst.

### Fiókok és visszaállás régebbi szerverre

A fiókok az adatkönyvtár `accounts.json` fájljában vannak. Ez a verzió legfeljebb 500 fiókot kezel. Egy korábbi szerver csak 50 fiókig fogadja el a fájlt, ezért több fiókkal csak a hozzá tartozó mentéssel együtt állj vissza.

A `REQUIRE_ACCOUNT=1` beállítás nélkül a szerver a korábbi szabályok szerint működik. Ha `HOST_PASSWORD` is van, az app és a weboldal új fiókhoz egyszer ezt a jelszót is kéri.

## Helyi indítás és tesztek

A projekt gyökerében Node.js 22 vagy újabb és npm szükséges. Az alábbi parancsok Bash alatt csak a helyi gépről elérhető szervert indítanak. A `DATA_DIR` értékét állítsd saját, a forrásfán kívüli adatkönyvtárra.

```bash
npm ci
npm test
REQUIRE_ACCOUNT=1 HOST=127.0.0.1 DATA_DIR="$HOME/.local/share/screeen-dev" npm start
```

Nyisd meg a [helyi oldalt](http://localhost:8080). `REQUIRE_ACCOUNT=1` nélkül és üres `HOST_PASSWORD` mellett bárki indíthat megosztást, fiók nélkül is. A TURN-integrációs teszthez telepített `turnserver` kell.

A natív alkalmazásokhoz CMake 3.20+ és C++17 fordító kell. Windowson MSVC-vel, Macen az Apple SDK-val dolgozz. Linuxon a közös mag, a tesztek és az `ss-cli` tesztkliens épül.

```bash
cmake -S native -B build-native -DCMAKE_BUILD_TYPE=Release
cmake --build build-native --config Release --parallel
ctest --test-dir build-native -C Release --output-on-failure
```

Macen az Apple Silicon célhoz az első parancshoz hozzáadható a `-DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=12.3` beállítás. A böngészős hang és titkosítás közös C++ kódját a [WebAssembly-fordító szkript](native/web/build.sh) építi újra a `WASI_SDK_PATH` alapján.

A külön tesztelhető C++-szerverhez C++20, Boost 1.81+ és ICU kell. Linuxon a közös szervertesztek így futtathatók az npm-függőségek telepítése után.

```bash
cmake -S server-cpp -B build-server -DCMAKE_BUILD_TYPE=Release
cmake --build build-server --parallel
SCREEEN_SERVER_BINARY="$PWD/build-server/screeen-server" node --test test/server.test.js test/server-relay.test.js test/branding.test.js
python3 test/release/security_smoke.py build-server/screeen-server
```

## Saját szerver Docker Compose-zal

Az alap [Compose-konfiguráció](docker-compose.yml) a Node.js-szervert, a HTTPS-t kezelő Caddyt és a coturn relét indítja. A [külön C++ tesztkörnyezet](server-cpp/stage.compose.yml) saját kötetet és külön titkokat használjon.

1. Irányítsd a saját domained DNS A rekordját a szerver nyilvános IPv4-címére. A mellékelt Caddy-beállítás a `www` nevet is kezeli. Ellenőrizd a DNS-t, a tűzfalat és a portütközéseket. Cloudflare esetén ehhez a felálláshoz közvetlen DNS-feloldást használj.
2. Új telepítéskor készíts `.env` fájlt a [.env.example](.env.example) alapján. Állítsd be a `DOMAIN`, `TURN_SECRET` és `TURN_EXTERNAL_IP` értékét. Megosztani és nézni fiókkal lehet (`REQUIRE_ACCOUNT=1`), fiókot pedig bárki létrehozhat, amíg a `REGISTRATION` értéke `open`. Ha már mindenkinek van fiókja, állítsd `closed` értékre. Használj külön erős titkokat, korlátozd a fájl olvasását, és tartsd távol a verziókezeléstől.
3. Indítsd a szolgáltatásokat a kiválasztott forrásverzió könyvtárából. Frissítés előtt kövesd a fenti mentési lépéseket. Jelszócserekor módosítsd a védett konfigurációt, majd hozd újra létre az érintett konténert.

```bash
docker compose up -d --build
docker compose ps
docker compose logs -f app
```

| Alapértelmezett port | Feladat |
| --- | --- |
| 80 és 443 TCP | HTTP, HTTPS és WebSocket |
| 443 UDP | HTTP/3 |
| 3479 UDP | Natív címfelderítés és relé |
| 3478 TCP és UDP | TURN |
| 49152–50151 UDP | TURN adatforgalom, a konfigurált tartomány szerint |

A belső alkalmazásportot tartsd a proxy mögött. A `TRUST_PROXY` beállítást csak akkor engedélyezd, ha a kliens IP-címét megbízható proxy adja át. A nyilvános elérés előtt ellenőrizd a TLS-t, az IP-alapú korlátozásokat és az üzemeltetési végpontok hozzáférését.

A Debianra és Ubuntura készült [telepítő](deploy/install.sh) rendszerszintű változtatásokat is végezhet. Docker-szolgáltatásokat állíthat le a 80/443-as port felszabadításához, módosíthatja a tűzfalat és bekapcsolhatja a BBR-t. Megosztott szerveren futtatás előtt nézd át a szkriptet és a meglévő szolgáltatásokat. Újrafuttatva frissít, de mindig azt az ágat, amelyen a mappa áll. Régebben klónozott mappában előbb válts a `main` ágra: `git fetch origin && git checkout main`.
