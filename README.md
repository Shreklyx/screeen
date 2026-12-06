> **Latest release candidate:** [RELEASE_VALIDATION.md](RELEASE_VALIDATION.md) supersedes older SLP1/HEVC status claims below. HEVC-only production video; FLAC; experimental macOS Main10/PQ; 3 Gbit/s configured network ceiling, not measured throughput.

# Screen Share – 4K képernyőmegosztás hanggal

## 2026-12-05 HEVC-only development checkpoint

The current user decision supersedes the older dual-mode roadmap: production desktop/browser clients use HEVC Main video only, lossless FLAC audio, and a configurable network budget up to 3,000,000 kbit/s (3 Gbit/s). SLP code remains for legacy fixtures and is not an active production video fallback. The actual HEVC Main codec target is limited to 800,000 kbit/s at most, and further limited by device capabilities and congestion; this is not a measured 3 Gbit/s throughput or aggregate network rate guarantee. No deployment or platform build is claimed. See `HEVC_UPGRADE.md` for exact work and limitations.


Saját szerveren futó képernyőmegosztó oldal: **veszteségmentes kép** (amit a rögzítés ad, az képpontra pontosan
érkezik meg – 4K-ig), **veszteségmentes rendszerhang** (sztereó, az asztali alkalmazással **5.1 / 7.1 térhang** is),
puffer nélküli átvitel.
Megosztást csak a **megosztási jelszóval** lehet indítani, nézni a linkkel bárki tud – regisztráció és telepítés nélkül, telefonon is.

- **Saját átvitel, sehol nincs WebRTC** (*közvetlen mód*, lásd lent) – puffer nélkül, végponttól végpontig titkosítva
  (X25519 és saját kódú titkosítás, lásd lent – a szerver sem látja a képet). **A szoba saját kulcsa a linkben** van a kód után
  (`mozizas.hu/#abc123.<26 betű>`): a link `#` utáni része soha nem jut el szerverhez, a két fél egymásnak igazolja,
  hogy ismeri, és belekerül a kulcsokba – így a szerver sem tud „közbeállni”. Aki csak a 6 jelű kódot írja be,
  annak is működik, de ellenőrzés nélkül. Két asztali alkalmazás között közvetlenül, UDP-n; böngészőben a szerver
  WebSocketjén át – ott a kép és a hang kódolója / dekódolója, a kulcscsere és a titkosítás is az alkalmazások saját
  C++ kódja WebAssemblyként (`native/web`).
- **Veszteségmentes kép (SLP1, saját kodek):** minden képkocka önálló, 8 bites BGRA kép (sRGB, SDR) – nincs H.264,
  nincs képek közötti tömörítés, nincs veszteséges tartalék. A kódoló a sorokat 1–64 képpontos darabokban írja le:
  szó szerinti képpontok, egy ismétlődő képpont, vagy a fölötte lévő sor ugyanazon képpontjainak másolata; ha így nem
  lenne kisebb, nyersen küldi (`native/common/pixel_lossless.cpp`). Egy kép legfeljebb 64 MiB: a 4K belefér, a 8K nem.
  **A kép minősége soha nem romlik:** egy lassú vonal miatt sem a képpontok, sem a felbontás nem változik – annál a
  nézőnél kevesebb kép jön másodpercenként. Az alkalmazásban: eredeti méret (60 FPS), 4K, 1440p és 1080p (60 vagy
  120 FPS), 720p (60 FPS); a kisebb méret felső korlát, a kép a rögzítéskor kicsinyül rá (böngészőből megosztva
  nincs kicsinyítés, lásd lent). A veszteségmentesség a kódoló bemenetétől számít: amit a rendszer rögzítése (és a
  választott kicsinyítés) ad, az érkezik meg. A kijelzés már nem az átvitel része: ha a néző ablaka kisebb a képnél
  (pl. telefonon), a kép kicsinyítve látszik – képpontra pontosan akkora ablakban, amekkora a kép. Álló képernyőnél
  az alkalmazás másodpercenként újraküldi az utolsó képet.
- **Az ára a sávszélesség: a képkockaszám a tartalomtól és a vonaltól függ.** Egy tömörítetlen kép 1080p-ben 8,3 MB,
  1440p-ben 14,7 MB, 4K-ban 33,2 MB. A megosztó a képeket a küldési kerethez ütemezi (egy kép után annyit vár, amennyi
  idő alatt a kép a kerettel átmegy): az alkalmazás 80 Mbit/s-mal számol, ha bármelyik néző nem a helyi hálózaton át
  néz, különben 400-zal; böngészőből a *Max. bitráta* (alapból 80). Az asztal, a szöveg jól tömöríthető (a 4K-s
  szintetikus asztali tesztkép ~150 KB), ez folyamatosan megy. Filmnél, videónál, játéknál szinte nincs két szomszédos,
  bitre egyforma képpont, ezek alig tömöríthetők: 80 Mbit/s-mal 1080p-ben kb. 1,2, 4K-ban kb. 0,3 kép jut egy
  másodpercre, helyi hálón (400 Mbit/s) kb. 6, illetve 1,5. Ezek a kódból számolt értékek, valódi vonalon nem mértük
  őket.
- **Kódolás a processzoron, mindenhol ugyanazzal a C++ kóddal:** az alkalmazásokban natívan, a böngészőben
  WebAssemblyként, külön szálon (`public/pixel-worker.js`, `public/ss-web.wasm`, forrás: `native/web/pixel_web.cpp`).
  Videókártyás kódoló (NVENC, Media Foundation, VideoToolbox, WebCodecs) képet már nem küld. A megosztó **egyszer**
  kódol minden nézőnek. A Windows-alkalmazás ablakában látszik: *Kép: 3840×2160 · SLP1 RGB lossless · … FPS ·
  … ms/kép* (a böngészőben a *Kódolás* dobozban: *SLP1 RGB · veszteségmentes*).
- **Veszteségmentes hang, saját kódolóval és dekódolóval** (`native/common/lossless.cpp`, könyvtár nélkül): 48 kHz-en
  FLAC, ha a minták pontosan a 24 bites rácson ülnek, különben (és más mintavételen) a nyers 32 bites lebegőpontos
  minták – mindkettő bitre pontos. A forrás saját mintavételén, átmintavételezés nélkül, 60 mintás csomagokban
  (48 kHz-en 1,25 ms); minden csomag az előzőt is hozza, ha belefér, így egy elveszett csomag hangja a következővel
  megérkezik. Szabványos FLAC – az ffmpeg
  dekódolója bitre ugyanazt adja vissza (CI). A weboldalon ugyanez a C++ kód fut WebAssemblyként. A néző nem
  mintavételez át és nem kever le: ha a kimenete más mintavételen szól, vagy kevesebb csatornája van, mint a
  forrásnak, a hang nem szól, és ezt kiírja (lásd a *Tippeket*).
- **Térhatású hang fejhallgatóhoz** (fejhallgató gomb, **H**): saját fejmodell (`native/common/spatial.cpp`) – a
  csatornák hangszórókként a fejed körül (sztereó ±30°, 5.1 / 7.1 a helyükön), fülenkénti késéssel és a fej
  árnyékával, egy kis térrel. **Macen AirPods-szal követi a fejed** (macOS 14-től): a hang a képernyőnél marad.
  Windowson, Macen és a weboldalon is (ott WebAssemblyből), 48 kHz-es hanggal.
- **5.1 / 7.1 térhang** (Windows alkalmazás): ha a megosztó gépen 5.1/7.1 hangszóró vagy 7.1-es fejhallgató van
  beállítva, az alkalmazás mind a 6 / 8 csatornát átküldi. Akinek a kimenetén legalább ennyi csatorna van (Chrome,
  Edge vagy az alkalmazás), **térhangot** kap. Lekeverés nincs: kevesebb hangszórón a hang nem szól, fejhallgatón a
  térhatás (**H**) az összes csatornát a két fülre adja. Böngészőből megosztva csak sztereó megy (a böngészők a
  rendszerhangot sztereóban adják).
- **Alacsony késleltetés, puffer nélkül**: a néző minden képkockát azonnal dekódol és kirajzol; ha a gép nem bírja a
  tempót, mindig csak a legfrissebb kép kerül ki. A megosztó sem állít sorba képeket: nézőnként egy kép megy éppen ki,
  és legfeljebb egy vár – egy újabb a várakozó helyére lép (a kihagyott képeket a nézőlista mutatja). Mérve (a CI
  végponttól végpontig tartó tesztjével, két natív `ss-cli` egy gépen, loopbacken, kis tesztképpel, valódi
  képrögzítés és kijelző nélkül): egy képkocka átvitele medián 0,2 ms (UDP), illetve 0,3 ms (WebSocket). A
  rögzítéstől a kijelzőig tartó késést SLP1-gyel valódi
  eszközökön még nem mértük (a korábbi, H.264-es mérések már nem érvényesek); egy nagy, rosszul tömöríthető kép
  átküldése maga is időbe telik. 0 ms nem lehetséges: a képet rögzíteni, kódolni, átküldeni, dekódolni és a
  monitornak kirajzolni is idő (60 Hz-en egy képkocka 16,7 ms). A késést méri is: a néző statisztikájában és a
  megosztó nézőlistájában nézőnként látszik.
- **Minden út mérve** (CI, két `ss-cli` egy gépen, kis szintetikus tesztkép, 12 Mbit/s-os keret, 20 ms-os hálózati
  szakaszok): közvetlenül (UDP) a medián 22,6 ms, a szerver reléjén át (két szakasz) 42,8 ms, WebSocketben 44,5 ms;
  1% csomagvesztésnél az UDP-utakon ugyanennyi, több kihagyott képpel. A böngészős nézők útján (WebSocket, a
  szerveren át) a néző minden képet **visszaigazol**: a megosztó új képet csak akkor küld, ha az előző már kiment, és
  amíg a legrégebbi, még vissza nem igazolt kép ~1 s-nál tovább vár valahol az úton (a szerver, a Caddy, a hálózati
  pufferek), az újakat eldobja – így a kép nem áll meg, de a késés ott egy másodperc körülire is nőhet: a képnél
  lassabb (8 Mbit/s-os) vonalon 1,3 s, 1% csomagvesztésnél 0,6 s volt a medián, BBR-rel (a telepítő bekapcsolja)
  53 ms. Egy 2 s-os kiesés után a kép visszajön: minden kép önálló, a következő teljes kép azonnal megjelenik.
- Élő beállítások megosztás közben (FPS, max. bitráta, tartalomtípus), forrásváltás, szüneteltetés,
  hangszint-mérő, nézőnkénti statisztika (FPS, Mbit/s, RTT, mért késés, kihagyott képek és hangcsomagok).
- **A szoba a szerver újraindulása után is megmarad, ugyanazzal a kóddal:** a szoba tokenje aláírt, így újraindulás
  után a megosztó alkalmazása magától visszaveszi a szobát, a nézők visszakapják a képet.
- **Állandó szoba, fix jelszóval:** megosztáskor bekapcsolható – mindig ugyanaz a kód, a szerver lemezen tartja
  (újraindulás után is ott van, a megosztó nélkül is), és **belépési jelszó** állítható a nézőknek (a szerver csak
  a hash-ét tárolja). A néző a jelszót a Nézés fülön / az oldalon megadja.
- **A szoba megmarad:** ha a megosztó újratölti az oldalt, bezárja a böngészőt vagy az alkalmazás ablakát, megszakad a
  nete, összeomlik / frissül az alkalmazás vagy újraindul a gép, a szoba (és a link) **10 percig** megmarad, a nézők
  benne várnak. Ha addig újra elindítja (a böngészőben újra megosztja), **ugyanabba a szobába** megy vissza – ugyanaz
  a kód, jelszó sem kell –, és a nézők maguktól visszakapják a képet. Az alkalmazás a nézett szobákba is visszamegy
  (összeomlás, frissítés, újraindítás után; a **Kilépés** gomb vagy a néző ablakának bezárása után nem). Végleg a
  **Megosztás vége** gombbal zárul a szoba.

## Telepítés a szerverre

A szerveren (SSH-val belépve), Debian 12/13 vagy Ubuntu 22.04/24.04:

```bash
git clone https://github.com/Shreklyx/screeen.git
cd screeen
sudo bash deploy/install.sh
```

A telepítő:

1. felteszi a Dockert (ha még nincs),
2. megkérdezi a domaint (`mozizas.hu`) és a **megosztási jelszót** (üresen hagyva generál egyet és kiírja),
3. ha egy másik Docker alkalmazás – pl. a **Sori** – foglalja a 80/443-as portot, **leállítja**: a konténerei
   megszűnnek, de az adatai (filmek, adatbázis) a lemezen maradnak, semmit nem töröl,
4. megnyitja a portokat a tűzfalon (ha `ufw` fut),
5. bekapcsolja a **BBR** torlódásvezérlést (ha a rendszermag tudja): a böngészős nézők felé veszteséges vonalon (wifi,
   mobil) is tartja a sebességet és nem tölti fel a hálózat puffereit – kisebb késés,
6. elindítja az oldalt, a **Caddy**-t (automatikus HTTPS, Let's Encrypt) és a **coturn** TURN relét.

Pár perc múlva él a **https://mozizas.hu**.

**DNS:** a domain `A` rekordja a szerver IP-jére mutasson, Cloudflare-nél **„DNS only”** (szürke felhő) módban.
`AAAA` (IPv6) rekordot ne vegyél fel: a Docker hálózat IPv4-es, IPv6-on minden látogató ugyanazzal a belső címmel
érkezne, és közös próbálkozási korláton osztoznának.

**Tűzfal:** ha a szolgáltató webes felületén is van tűzfal, ott ezeket engedd:

| Port | Protokoll | Mire |
| --- | --- | --- |
| 80, 443 | TCP | weboldal (HTTPS) |
| 443 | UDP | HTTP/3 |
| 3478 | TCP + UDP | TURN relé |
| 49152–50151 | UDP | TURN relé adatforgalma |

### Frissítés, napló, jelszócsere

```bash
sudo bash deploy/install.sh          # frissítés: új kód letöltése + újraindítás
sudo docker compose logs -f app      # napló (caddy, turn is)
```

- **A veszteségmentes képhez a weboldalt és a szervert is frissíteni kell:** futtasd a szerveren a
  `sudo bash deploy/install.sh`-t (a szerver biztonsági javításai is csak így élnek). Addig a böngészők a régi
  (H.264-es) oldalt kapják, ami az új alkalmazásokkal nem cserél képet; a frissítés előtt megnyitott oldalt újra kell
  tölteni. Az alkalmazások maguktól frissülnek (a
  `desktop-latest` kiadásból).
- **Jelszócsere:** futtasd újra a telepítőt, és a „Megtartod a jelenlegi megosztási jelszót?” kérdésre válaszolj `n`-nel.
  A jelszó a `.env` fájlban is megtalálható: `sudo grep HOST_PASSWORD .env`.
- **A Sori újraindítása** (ha valaha kell): `sudo docker compose down` ebben a mappában, majd a Sori mappájában
  `sudo docker compose up -d`.

## Használat

1. Nyisd meg az oldalt **Chrome**-ban, **Edge**-ben, **Firefoxban** vagy **Safariban** (számítógépen), írd be a megosztási jelszót, és kattints a
   **Képernyő megosztása** gombra.
2. Válaszd ki, mit osztasz meg, majd küldd el a kapott linket (vagy a 6 karakteres kódot) a nézőknek.
3. A nézők megnyitják a linket bármilyen friss böngészőben (telefonon is). Ami nagyon régi (VideoFrame vagy
   WebAssembly nélküli) böngésző, az üzenetet kap, hogy frissítsen vagy használja az alkalmazást.
4. **Chat:** a szobában mindenki – a megosztó és minden néző, böngészőben és alkalmazásban – ír mindenkinek. A
   megosztónál a *Chat* doboz a meghívó alatt; a nézőnél a kép mellett (széles ablakban eleve nyitva, keskenyen
   alatta, teljes képernyőn is látszik), **C**-vel nyílik / csukódik. Csukott chatnél a gombon a számláló mutatja, mi
   jött, és az új üzenet pár másodpercre a képen is megjelenik. A neved a *Neved* mezőben adhatod meg (a gép
   megjegyzi); enélkül *Megosztó* / *Néző 1, 2…*. Aki később jön, megkapja az utolsó 50 üzenetet.

### Hang Windows 10 / 11 alatt

- **Teljes képernyő** megosztásakor pipáld be a **Rendszerhang megosztása** négyzetet a Chrome/Edge ablakában.
- Ha csak egy böngészőfül hangja kell (pl. egy film), válaszd a **Chrome-lap** fület, és kapcsold be a lap hangjának megosztását.
- Ha egy ablak megosztásakor nincs hang, oszd meg inkább a teljes képernyőt. A megosztó oldalon a **Hang** doboz
  csíkja mutatja, hogy megy-e hang.

### Mac

- Első megosztáskor engedélyezd a böngészőnek a képernyőfelvételt: *Rendszerbeállítások → Adatvédelem és biztonság →
  Képernyőfelvétel* (újabb macOS-en *Képernyő- és rendszerhangfelvétel*), majd indítsd újra a böngészőt.
- Hang: a Mac **teljes rendszerhangjához az asztali alkalmazás** kell (lent) – semmit nem kell mellé telepíteni.
  Böngészőből egy Chrome-lap hangja megosztható (*Chrome-lap* fül → lap hangja).
- **Safari:** a képernyő megosztása megy, a gép hangja nem (a Safari nem adja). Hanghoz a **Hangforrás** listából
  választható egy hangbemenet, vagy oszd meg Chrome-ból / a Mac alkalmazásból.

### iPhone / iPad

- **Nézni** Safariban lehet. Alkalmazásként: Safari → **Megosztás** gomb (négyzet felfelé nyíllal) →
  **Főképernyőhöz adás**. Utána ikonról indul, teljes képernyőn (App Store nem kell). A kapott link Safariban nyílik
  meg; a főképernyős alkalmazásban a kódot a **Nézek** mezőbe írd. Fekvő telefonon a kép kitölti a kijelzőt.
- **Megosztani** a böngészőből nem lehet (az Apple egyik iOS-böngészőben sem engedi): megosztani számítógépről
  lehet (az asztali alkalmazással vagy a böngészőből).

### Tippek, hogy ne akadjon

- **Vezetékes net** a megosztó gépen, és minél több feltöltési sávszélesség: az alkalmazás nézőnként legfeljebb
  80 Mbit/s-ot küld, ha mindenki a helyi hálón néz, 400-at (böngészőből a *Max. bitráta* szerint – alapból 80, helyi
  hálón érdemes feljebb venni). Ami a vonalból hiányzik, az kevesebb képkocka, nem rosszabb kép.
- Mozgó képhez (film, játék): a képkockaszámot a vonal adja (lásd fent) – helyi hálón, vagy az alkalmazásban kisebb
  felbontással több kép megy át másodpercenként.
- A megosztó egyszer kódol minden nézőnek. A böngészős nézők képe a szerveren át megy (böngészőből nem lehet UDP-t
  küldeni), ezért sok böngészős nézőnél a szerver feltöltési sávszélessége a korlát – az alkalmazások közvetlenül is
  tudnak egymásnak küldeni.
- A néző statisztikájában (**S** billentyű) a **Kapcsolat** sor mutatja, merre megy a kép (helyi hálózat /
  interneten át / a szerveren át).
- **Nincs hang a nézőnél,** és a statisztikája (**S**) szerint más a kimenet mintavétele vagy kevesebb a csatornája
  (az alkalmazásban *nem támogatott hangkimenet*, a böngészőben *A kimenet … Hz / … csatorna, a forrás …*): állítsd
  a néző hangkimenetét a megosztóéval azonos mintavételre (általában 48 kHz); 5.1 / 7.1-et sztereó fejhallgatón a
  térhatással (**H**) lehet hallgatni.

## Asztali alkalmazás (Windows, Mac)

Letöltés: a weboldal főoldalán, vagy <https://github.com/Shreklyx/screeen/releases/tag/desktop-latest>
(**ScreenShare-Setup.exe** Windowsra – 64 bites, **ScreenShare-mac.dmg** Macre – csak Apple Silicon: M1 és újabb, macOS 12.3+).

**Natív alkalmazás, Electron és Chromium nélkül** (`native/`): Windowson egyetlen ~1,5 MB-os program (Win32,
Direct3D 11, WASAPI), Macen egy ~2 MB-os alkalmazás (AppKit, ScreenCaptureKit, Metal, Core
Audio). A két alkalmazás közös C++ magja (`native/core`) végzi a kapcsolódást a szerverhez és a közvetlen mód
átvitelét (lásd lent). A szervert (mindig `https://mozizas.hu`, az alkalmazásban nem írható át) csak a
kapcsolódáshoz, a relékhez és a nézőknek küldött linkhez használja. Macen a rendszer saját vezérlőivel (macOS 26-on
Liquid Glass) és a szokásos Névjegy panellel; Windowson ugyanez az elrendezés (Direct2D-vel rajzolva, a Windows saját,
sötét menüivel): kompakt ablak, Megosztás / Nézés kapcsoló, csoportosított beállítások, kis Névjegy ablak.

- **Megosztás:** jelszó (Windowson DPAPI-val, Macen a Kulcskarikában megjegyezve), képernyő, minőség (eredeti méret;
  4K, 1440p, 1080p 60 vagy 120 FPS-sel; 720p – mind veszteségmentes), a gép hangja. A szobakód és a link után a
  nézőlista: ki milyen úton (helyi hálózat / internet / szerveren át), hány FPS-sel, hány Mbit/s-mal, RTT-vel és mért
  késéssel néz, és hány képet / hangcsomagot hagyott ki neki a megosztó.
- **Windows:** a DXGI Desktop Duplication abban a pillanatban adja a képet, amikor a Windows összeállította (az
  egérmutató berajzolva, kisebb választott méretnél a kicsinyítés a GPU-n); a képet a processzor olvassa vissza és
  kódolja SLP1-be. HDR-be kapcsolt kijelzőt nem oszt meg (onnan csak a HDR-kép átszámolt, 8 bites másolata jönne):
  ilyenkor a megosztás nem indul el, és kiírja, hogyan kapcsold ki a HDR-t (*Gépház → Rendszer → Kijelző → HDR
  használata*). 10 bites (nem HDR) kijelzőn a 8 bites asztalt osztja meg, és ezt az ablakban kiírja. A gép teljes
  hangja WASAPI loopbackkel, a hangkártya saját mintavételén – **5.1 / 7.1 térhangban** is, ha a hangszóró-beállítás
  az.
- **Mac:** a ScreenCaptureKit a kirajzolás pillanatában adja a képet (8 bites BGRA, sRGB, már a választott méretre
  méretezve), a processzor kódolja SLP1-be; a gép hangja macOS 13-tól, semmit nem kell mellé telepíteni – ha a Mac
  hangkimenete 48 kHz-en (vagy 8 / 16 / 24 kHz-en) szól, legfeljebb sztereóban; 44,1 kHz-en vagy több csatornán az
  ablak kiírja, hogy a rendszerhang formátuma nem rögzíthető veszteségmentesen, és hang nélkül oszt meg.
- **Nézés:** kód vagy link; a képkockákat a processzor dekódolja – Windowson Direct3D 11-es textúrába, és egy
  flip-model swap chain minden képet azonnal kirak; Macen közvetlenül IOSurface-okba, és Metal rajzolja ki –, a hang
  veszteségmentes, kis pufferrel. **F** / dupla kattintás: teljes képernyő, **S**: statisztika, **M**: némítás. Ha a
  gép lemarad (elfoglalt processzor), mindig a legfrissebb kép kerül ki, nem gyűlik késés.
- **Több ablak – több szoba egyszerre** (akár hat vagy több): Windowson a **＋** gomb (a kezdőképernyőn és a nézés
  sávjában), **Ctrl+N**, vagy a tálcán az ikon jobb gombos menüje → *Új ablak*; Macen *Fájl → Új ablak* (**⌘N**),
  a Dock ikonjának menüje, vagy a nézés sávjának **＋** gombja. Minden ablak külön néz (vagy oszt meg), saját
  hanggal és hangerővel; a címsorban (Macen az *Ablak* menüben) a szoba kódja.
- **Chat** (megosztáskor és nézéskor is): a megosztó ablakában a *Chat* doboz, nézéskor a kép jobb oldalán a panel
  (a sáv chat gombja vagy **C**; Esc-kel vissza a kép billentyűihez). Csukott panelnél a gombon a számláló, az új
  üzenet pedig buborékban a kép bal alsó sarkában (teljes képernyőn is) – rákattintva nyílik a chat; ha az ablak
  nincs előtérben, a tálcán villog. A név a *Neved* mezőben (a gép megjegyzi), a nézők listájában is látszik.
- **Hang:** ha menet közben más lesz a gép hangeszköze (fülhallgató, Bluetooth, elalvó monitorhangszóró), a
  megosztás és a nézés is magától átvált rá. A néző a mintákhoz csak a hangerővel és a térhatással nyúl. Akadás után
  nem ugorja át a felgyűlt hangot, hanem késve lejátssza (kb. 1 s lemaradás fölött újrakezdi); a hiányzó mintákat
  és az átugrott hangkereteket a statisztika (**S**) számolja. Ha a megosztó újraindul, a hang azonnal visszajön.
- **Frissítés:** induláskor megnézi (`native-latest.json`), van-e új verzió; Windowson letölti és csendben telepíti,
  majd újraindul; Macen letölti, kicseréli magát és újraindul. A korábbi (Electron) alkalmazás is erre frissül:
  Windowson magától (a telepítő eltávolítja az Electron-os változatot), Macen a *Letöltés* gombbal a DMG-t kapod –
  húzd az Alkalmazások mappába. **A 2.0.75-ös és korábbi (még H.264-es) alkalmazások az újjal nem cserélnek képet**
  (a chat megy): a szerver és az új fél elutasítja őket, és kiírja, miért – mindenki frissítsen.

### Közvetlen mód (WebRTC nélkül – alkalmazásban és böngészőben)

A kép a saját átvitelünkkel megy, nem WebRTC-vel. Ha a megosztó és a néző is az asztali alkalmazást használja, a
lehető legrövidebb úton:

- a megosztó gép **egyszer** kódol (SLP1, a processzoron – lásd fent) minden nézőnek, és ha az előző kép még nem
  ment tovább, a következőt kihagyja ahelyett, hogy sorba állna (a sor csak késés); nézőnként egy kép megy éppen ki,
  és legfeljebb egy vár – egy újabb a várakozó helyére lép, a kihagyott képet számolja;
- a képkockák ~1,1 KB-os UDP-csomagokban mennek, titkosítva (a kulcsot a két alkalmazás X25519-cel
  egyezteti, a szerver sem látja a képet), nézőnként ütemezve (a küldési keret 3-szorosával, helyi hálón gyorsabban);
  a hang és a vezérlés nem vár egy nagy kép csomagjai mögött;
- a titkosítás **mindenhol saját kód** (`native/core/crypto_core.cpp`) – az alkalmazásokban, a weboldalon
  (ugyanez a C++ kód WebAssemblyként) és a szerveren is –, könyvtár nélkül, de szabványos algoritmusokkal (X25519,
  HKDF-SHA256, AES-128-GCM, HMAC, a szerver jelszavaihoz scrypt – saját titkosító algoritmust kitalálni nem
  biztonságos). **Két alkalmazás között AEGIS-128L** (RFC 10032 – a CAESAR-verseny győztese): az AES körfüggvényére
  épül, a processzor AES-utasításain fut (x86: AES-NI, Apple Silicon: ARMv8 AES), és kb. 1,6–2×-ese az AES-GCM
  sebességének – egy mag ~6–7 GB/s; egy régebbi alkalmazással AES-128-GCM (egyszerre nyolc blokk, AES-NI +
  PCLMULQDQ / ARMv8 AES + PMULL). Ahol nincs AES-utasítás (régi processzor), állandó idejű (a kulcsot az időzítésen sem eláruló) kód fut,
  SIMD-del nyolc blokk egyszerre. **Böngészővel** a kapcsolat ChaCha20-Poly1305-öt használ (RFC 8439 – a két fél
  egyezteti; két alkalmazás között AEGIS-128L marad): a WebAssemblynek nincs AES-utasítása, a ChaCha20 viszont
  szoftverben is gyors – a saját kódunk a böngészőben ~550–670 MB/s, gyorsabb a böngésző beépített AES-ének
  (WebCrypto) használatánál is, és nem kell ígéretekre (promise) várnia csomagonként. A véletlenszámok a rendszeréi. A
  tesztek (`native/tests/crypto_test.cpp`, `test/ss-web.test.js`) a szabványok tesztvektoraival és OpenSSL-lel
  számolt hosszú sorozatokkal ellenőrzik minden változatát;
- a néző **puffer nélkül** dolgozik: minden teljes képkockát azonnal dekódol, és egy alacsony késleltetésű
  („desynchronized”) vásznon rajzolja ki, amely nem vár a böngésző képösszeállítására; ha a gép nem bírja a tempót,
  mindig csak a legfrissebb kép kerül ki;
- elveszett csomagot a néző azonnal újrakér (NACK) – a megosztó ehhez nézőnként a legutóbbi 128 képet (legfeljebb
  64 MiB-ot) tartja meg; ha egy kép így sem lesz teljes, a néző kihagyja: minden kép önálló, a következő teljes kép
  azonnal megjelenik; félkész képekből a néző legfeljebb 96 MiB-ot gyűjt;
- **javítócsomagok (FEC):** ha egy néző interneten át csomagokat veszít, a megosztó minden 10 (1% veszteség felett
  5) csomaghoz egy paritáscsomagot is küld – a csoportból bármelyik elveszett csomagot a néző azonnal visszaállítja,
  nem kell egy oda-vissza utat várnia rá (helyi hálózaton nem kell, ott az újrakérés ~1 ms); a régebbi nézők nem
  kapnak ilyet;
- a hang veszteségmentes (FLAC vagy nyers float32, saját C++ kódoló és dekódoló), 60 mintás csomagokban (48 kHz-en
  1,25 ms), 5.1/7.1 is (csatornapáronként); a néző 5 ms előnnyel kezdi lejátszani, és nem ugorja át a hangot (lásd
  fent); Windowson a hangkártya legrövidebb periódusával szól, ahol az eszköz tudja (Windows 10+: gyakran 2,7–3 ms,
  10 helyett), Macen 64 mintás (~1,3 ms) pufferrel;
- kapcsolat: a két alkalmazás a szerver UDP-portján (**3479**) megtudja a saját nyilvános címét, és közvetlenül
  egymásnak küld (helyi hálózaton a helyi címen); ha ez nem megy, a szerver továbbítja a (titkosított) csomagokat
  (3479/udp, vagy a TURN szerveren át); ha semmilyen UDP nem jut át (szigorú tűzfal), a szerver HTTPS-portján,
  WebSocketben mennek. Két alkalmazás között **nincs WebRTC**: ha a kapcsolat megszakad, újra felépül;
- a küldési keret fix: 80 Mbit/s, ha bármelyik néző nem a helyi hálózaton át néz (interneten, a szerver reléjén vagy
  WebSocketen át), különben 400; a nézők gondja sem viszi lejjebb. A megosztó a képeket ehhez ütemezi: nagy képeknél
  kevesebb kép megy másodpercenként, a kép maga és a felbontása nem változik.

A néző statisztikájában (**S**) a *Késés (mért)* a valódi, végponttól végpontig mért
késés (a megosztó gépen a rögzítéstől a néző vásznára rajzolásig, a két gép órájának eltérésével korrigálva).
**Böngészőben is** (Chrome, Edge, Firefox, Safari – ahol van VideoFrame és WebAssembly; `public/direct-web.js`): ugyanez a
protokoll és ugyanaz a végponttól végpontig titkosítás, de mivel böngészőből nem lehet UDP-t küldeni, a csomagok
WebSocketben, a szerver HTTPS-portján (`wss://…/direct`) mennek, és a szerver adja tovább őket (a képet nem látja).
Ezen az úton egy képkocka egy csomag (a TCP nem veszít el semmit, nincs újrakérés); ha a néző vonala nem bírja, a
megosztó a képkockát eldobja ahelyett, hogy sorba állítaná (új képet csak akkor küld, ha az előző már kiment) – mivel
minden kép önálló, a következő teljes kép azonnal megjelenik, a kép nem marad állva. A néző itt is puffer nélkül,
minden képet azonnal kirajzol. Így megy alkalmazás → böngésző, böngésző →
böngésző és böngésző → alkalmazás. A kép kódolója és dekódolója az alkalmazások C++ kódja WebAssemblyként, külön
szálon (Worker); a kulcscsere és a titkosítás itt is a saját kódunk (X25519, HKDF,
ChaCha20-Poly1305 – az alkalmazásokéval azonos C++ kód WebAssemblyként; egy még nem frissült alkalmazással
AES-128-GCM), és a hang veszteségmentes FLAC is az alkalmazások saját C++ kódja (`public/ss-web.wasm`, forrás:
`native/web`). A megosztó a képet és a hangot a
`MediaStreamTrackProcessor`-ral olvassa (Chrome, Edge), ahol ez nincs (Firefox, Safari), egy videóelemből
(`requestVideoFrameCallback`) és egy AudioWorkletből. A böngésző a rögzített képet a kódoló előtt átalakíthatja (pl.
vásznon át, sRGB-be): a veszteségmentesség a kódoló bemenetétől számít. A megosztó oldal nem alakít és nem
kicsinyít: ha a böngésző nem 8 bites sRGB képet ad, vagy a forrás nagyobb a választott felbontásnál, a kép küldése
leáll, és a *Kódolás* doboz kiírja, miért (nagyobb forrásnál: válaszd a natív felbontást – az *Automatikus* is az,
60 FPS-sel). A böngészős megosztást eddig Chromiumban próbáltuk
ki (CI), Firefoxban és Safariban még nem. **WebRTC sehol nincs** az oldalon; ahol a böngésző ezt sem
tudja (nagyon régi, VideoFrame vagy WebAssembly nélküli böngésző), a néző üzenetet kap, és a megosztó nézőlistájában
is látszik, miért nem kap képet.

Windowson az első közvetlen kapcsolatnál a Windows tűzfal rákérdezhet a Screen Share-re: engedélyezd (enélkül is
működik, de a helyi hálózaton a közvetlen út biztosabb). A szerveren a telepítő megnyitja a **3479/udp** portot; ha a
szolgáltatónak külön tűzfala van, ott is engedd.

**Telepítés:** az alkalmazás nincs Microsofttal / Apple-lel aláírva (ahhoz fizetős fejlesztői fiók kell), ezért:

- Windows: „A Windows megvédte a számítógépet” → **További információ → Futtatás mindenképp**.
- Mac: első indításkor jobb klikk az alkalmazáson → **Megnyitás** (vagy *Rendszerbeállítások → Adatvédelem és
  biztonság → Megnyitás mindenképp*), majd engedélyezd a **Képernyőfelvételt** és indítsd újra.

**Mac hang:** macOS 13 vagy újabb kell, külön program nem. Első megosztáskor a macOS rákérdez a
**rendszerhang-felvételre** – engedélyezd. Ha korábban elutasítottad: *Rendszerbeállítások → Adatvédelem és biztonság →
Képernyő- és rendszerhangfelvétel* → kapcsold be a Screen Share-t a rendszerhang-felvételnél, majd indítsd újra.

**7.1 hang Windowson:** *Gépház → Rendszer → Hang → (kimeneti eszköz) → Formátum / Hangszóró-beállítás*: 7.1 vagy
5.1 – ha ez sztereó, sztereó megy. A megosztó ablakában látszik: *hang: 48000 Hz, 8 csatorna*; a néző
statisztikájában (**S**) ugyanez, és ha a kimenete így nem tudja lejátszani: *nem támogatott hangkimenet*.


A `native/` mappában van. A GitHub Actions (`.github/workflows/native.yml`) minden változásnál lefordítja (Windows:
MSVC, Mac: csak Apple Silicon – arm64, M1-re hangolva), és a CI gépeken valódi megosztással és nézéssel teszteli (az
alkalmazás megoszt egy natív nézőnek, és néz egy natív megosztót), majd feltölti a `desktop-latest` kiadásba. Kézzel:

```bash
cmake -S native -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build   # Windows (MSVC) / Mac / Linux (csak a mag + tesztek)
build/sscore_test                                                            # a mag tesztjei
build/pixel_lossless_test                                                    # a képkodek (SLP1) tesztjei
```

Macen: `-DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_CXX_FLAGS=-mcpu=apple-m1 -DCMAKE_OSX_DEPLOYMENT_TARGET=12.3` (csak Apple Silicon).
A `build/ss-cli` parancssoros megosztó / néző (teszteléshez: `ss-cli host --server … --password … --pattern [--bars]`
– egy SLP1 tesztképet oszt meg –, `ss-cli view --server … --code …`).

## Fejlesztés

```bash
npm install
HOST_PASSWORD=titok123 npm start     # http://localhost:8080
npm test                              # szerver, közvetlen mód (UDP-átvitel, relé, hang), képkodek, WebAssembly tesztek
WASI_SDK_PATH=/opt/wasi-sdk native/web/build.sh  # public/ss-web.wasm: wasi-sdk 25 (a CI SHA-256-tal rögzíti), lásd .github/workflows/web.yml
python test/browser/pixel_session.py  # böngészős megosztó → böngészős néző (Playwright, Chromium)
```

A képernyőmegosztás csak HTTPS-en vagy `localhost`-on működik. TURN nélkül (üres `TURN_SECRET`) az alkalmazások a
szerver 3479/udp reléjét vagy a WebSocketet használják. A `ss-web.wasm` reprodukálható: a CI újraépíti a forrásból,
és ellenőrzi, hogy bájtra egyezik a feltöltöttel.

## Hogyan működik

- `server/server.js` – Node.js szerver (egyetlen függőség: `ws`): kiszolgálja az oldalt biztonsági fejlécekkel (CSP stb.),
  a `/ws` WebSocketen szobákat kezel és továbbítja a kapcsolatfelépítő üzeneteket (a közvetlen mód ajánlatai – a
  médiaprofilt, `slp1-flac-f32-v1`, itt is ellenőrzi) a megosztó és a nézők között, a `/direct` WebSocketen a
  böngészők (titkosított) csomagjait adja tovább, és az alkalmazásoknak 24 órás TURN jelszavakat ad (TURN REST API).
  Jelszó- és csatlakozási próbálkozások IP-nként korlátozva; a `/direct` WebSocketen a munkamenet igazolásáig csak
  kis (64 KiB-os) üzenet mehet, és egy kapcsolat 10 másodpercenként legfeljebb 20 pinget küldhet.
- `server-cpp/` – ugyanez natív C++-ban (Boost.Asio / Beast / JSON, ICU): lefordul, és ugyanaz a 22 szerverteszt megy
  át rajta, mint a Node-szerveren (CI: `cpp-server`), de **nincs élesítve** – a Node-szerver marad.
- `public/` – a böngészős oldal, WebRTC nélkül: a megosztó a képernyőt `getDisplayMedia()`-val rögzíti, külön szálon a
  saját C++ kódunkkal (WebAssembly) egyszer kódolja (SLP1, a hang veszteségmentes FLAC / float32), és a közvetlen mód
  protokolljával küldi minden nézőnek (lásd lent).
- Közvetlen mód: `native/core` (a natív alkalmazások közös C++ magja: X25519-cel egyeztetett, saját kódú titkosítás –
  lásd lent –, darabolás, nézőnkénti ütemezés, NACK, óra-egyeztetés, lyukasztás a NAT-on, szerveres / TURN relé,
  WebSocket-tartalék, a megosztó és a néző logikája), `server/direct-relay.js` (a szerver 3479/udp portja:
  címfelderítés és relé, csak a munkamenet titkával regisztrált címek felé), `public/app.js` *DIRECT MODE* része
  (rögzítés, kirajzolás, hang), `public/pixel-worker.js` (a kép kódolója / dekódolója külön szálon),
  `public/direct-audio.js` (hanglejátszó AudioWorklet), `public/direct-web.js` (ugyanez a
  böngészőben: a saját titkosításunk WebAssemblyként + WebSocket a szerveren át), `public/capture-audio.js` (a megosztó hangja
  ott, ahol nincs `MediaStreamTrackProcessor`), `public/ss-web.js` + `native/web` (a képkodek, a FLAC kódoló /
  dekódoló, a térhatás fejmodellje és a titkosítás – az alkalmazások C++ kódja WebAssemblyként),
  `public/pixel-lossless.js` (az SLP1 JavaScriptben – csak a tesztek összevetéséhez), `test/direct-reference.cjs`
  (a protokoll JavaScriptben, a tesztek használják).
- `native/windows` (Win32 + Direct3D 11: DXGI képrögzítés, visszaolvasás a processzorra, flip-model megjelenítés,
  WASAPI hang, NSIS telepítő; a korábbi NVENC / Media Foundation H.264-kód – az NVIDIA Video Codec SDK API-fejléce a
  `native/third_party/nvenc` mappában, MIT licenc – még a forrásban van, de képet nem küld vele), `native/mac`
  (AppKit, ScreenCaptureKit, Metal + IOSurface, Core Audio), `native/common` (a képkodek: SLP1 –
  `pixel_lossless.cpp`; a HDR-hez / 8K-hoz szánt, csempés SLP2 – `pixel_tiles.cpp` – egyelőre csak kodek és teszt, az
  alkalmazások nem használják –, a FLAC, a térhatás és a nézők hangpuffere).
- `docker-compose.yml` – `app` (Node), `caddy` (HTTPS, beállítás: `deploy/caddy/Caddyfile`), `turn` (coturn, host
  hálózaton; a belső/foglalt címek felé tiltott relézéssel).

A veszteségmentes motor műszaki összefoglalója (angolul): [LOSSLESS_ENGINE.md](LOSSLESS_ENGINE.md).

## Metal checkpoint
See [METAL_UPGRADE.md](METAL_UPGRADE.md) for NV12/Metal implementation and outstanding platform tests, and [GITHUB_UPLOAD.md](GITHUB_UPLOAD.md) for a non-deploying GitHub upload branch.
