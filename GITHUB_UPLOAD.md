# Feltöltés a meglévő GitHub repóba (Mac Terminal)

A ZIP tartalma a repó gyökere, beleértve a rejtett .github mappát is. Ne töltsd fel magát a ZIP-et a forrás helyett. Külön branchre töltsd fel először, ne az éles main ágra.

```bash
cd ~/Downloads
mkdir -p Screeen_Metal_Source
unzip Screeen_Metal_HEVC_3000_GitHub.zip -d Screeen_Metal_Source
git clone https://github.com/Shreklyx/screeen.git screeen-metal-repo
cd screeen-metal-repo
# Indulj a távoli alapértelmezett ágból, vagy szükség esetén a megfelelő Claude-branchből.
git switch -c metal-hevc-upgrade
rsync -av --exclude='.git' ../Screeen_Metal_Source/ ./
git status --short
git diff --stat
git add -A
git diff --cached --stat
git commit -m "Optimize HEVC pipeline for Apple Silicon Metal"
git push -u origin metal-hevc-upgrade
```

GitHub: Actions → Metal HEVC validation (no deployment). A futás végén a ScreenShare-Metal-test artifact letölthető, amennyiben a macOS build sikerül. A repó egyéb, régebbi workflow-jai main vagy Claude-branch push esetén éles kiadást is indíthatnak; ellenőrizd a diffet és a teljes tesztelést, mielőtt egyesíted. A fenti lépések nem módosítják automatikusan az éles szervert. Ha a branch már létezik, ne használd a force push-t; válassz új branchet vagy egyeztesd a változásokat.
