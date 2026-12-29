# Zeylu fejlesztői tesztgép: telepítés, ellenőrzés és eltávolítás ezen a Windows-gépen.
#   Telepites.cmd                végigvezet a lépéseken; mindegyikről előbb megmondja, mit változtat
#   Telepites.cmd -Ellenorzes    csak megnézi, mi van a helyén, semmihez nem nyúl
#   Eltavolitas.cmd              visszaállít mindent, amit ez a telepítő változtatott
# Amit nem tesz: nem kapcsol ki védelmet (UAC, Secure Boot, illesztőprogram-aláírás, memóriaintegritás, Defender), nem
# állít be automatikus belépést, nem tárol jelszót, és a Mac nem kap rendszergazdai jogot.
param([switch]$Ellenorzes, [switch]$Eltavolitas, [string]$Tulajdonos = '', [string]$Csomag = '', [switch]$CsakBetolt)

$ErrorActionPreference = 'Stop'
$Fiok = 'zeylu-dev'
$Szolgaltatas = 'ZeyluDevRunner'
$Tuzfalszabaly = 'ZeyluDev-SSH'
$Jel = @('# >>> zeylu-dev (Zeylu fejlesztoi tesztgep; az Eltavolitas.cmd kiveszi)', '# <<< zeylu-dev')
$Halozat = @('LocalSubnet', '100.64.0.0/10') # (a helyi hálózat és a Tailscale)

function Helyek([string]$gyoker, [string]$ssh) {
  $script:Gyoker = $gyoker
  $script:Program = Join-Path $gyoker 'program'
  $script:Adat = Join-Path $gyoker 'adat'
  $script:SshMappa = $ssh
  $script:SshBeallitas = Join-Path $ssh 'sshd_config'
}

# ---- a képernyő és a kérdések ----

function Ir([string]$szoveg, [string]$szin = 'Gray') { Write-Host $szoveg -ForegroundColor $szin }
function Kerdez([string]$kerdes, [bool]$alap = $true) {
  $jel = if ($alap) { 'I/n' } else { 'i/N' }
  while ($true) {
    $v = (Read-Host "$kerdes [$jel]").Trim().ToLowerInvariant()
    if ($v -eq '') { return $alap }
    if ($v -in 'i', 'igen', 'y') { return $true }
    if ($v -in 'n', 'nem') { return $false }
  }
}
function Beker([string]$kerdes, [string]$alap) {
  $v = (Read-Host "$kerdes [$alap]").Trim()
  if ($v -eq '') { $alap } else { $v }
}

# ---- amit a Windowstól kérünk (a próbák ezeket cserélik ki) ----

function Rendszer([string]$nev, [string[]]$parameterek) {
  $ErrorActionPreference = 'Continue' # (a program hibaszövege nem kivétel; a kilépési kódja számít)
  $ki = & (Join-Path $env:SystemRoot "System32\$nev") @parameterek 2>&1 | Out-String
  if ($LASTEXITCODE -ne 0) { throw "$nev $($parameterek[0]): $($ki.Trim())" }
  $ki
}
function RegiszterOlvas([string]$kulcs, [string]$nev) { try { (Get-ItemProperty -LiteralPath "Registry::$kulcs" -Name $nev -ErrorAction Stop).$nev } catch { $null } }
function RegiszterIr([string]$kulcs, [string]$nev, $ertek, [string]$tipus = 'String') {
  if (-not (Test-Path -LiteralPath "Registry::$kulcs")) { New-Item -Path "Registry::$kulcs" -Force | Out-Null }
  New-ItemProperty -LiteralPath "Registry::$kulcs" -Name $nev -Value $ertek -PropertyType $tipus -Force | Out-Null
}
function RegiszterTorol([string]$kulcs, [string]$nev) { Remove-ItemProperty -LiteralPath "Registry::$kulcs" -Name $nev -ErrorAction SilentlyContinue }
function SajatSid { [Security.Principal.WindowsIdentity]::GetCurrent().User.Value }
function Rendszergazda { ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator) }
function FiokSid { $f = Get-LocalUser -Name $Fiok -ErrorAction SilentlyContinue; if ($f) { $f.SID.Value } }
function SzolgaltatasSid { [regex]::Match((Rendszer 'sc.exe' @('showsid', $Szolgaltatas)), 'S-1-5-80-[\d-]+').Value }
function SshProgram { Join-Path $env:SystemRoot 'System32\OpenSSH\sshd.exe' }
function SshJo([string]$fajl) { # (a kiszolgáló maga mondja meg, érti-e a beállításait)
  $ErrorActionPreference = 'Continue'
  $ki = & (SshProgram) -t -f $fajl 2>&1 | Out-String
  if ($LASTEXITCODE -eq 0) { '' } else { "hibás SSH-beállítás: $($ki.Trim())" }
}
function Futtat([string]$program, [string[]]$parameterek) {
  $ErrorActionPreference = 'Continue'
  $ki = & $program @parameterek 2>&1 | Out-String
  @{ kod = $LASTEXITCODE; szoveg = $ki.Trim() }
}
function InditTulajdonoskent([string]$program) { Start-Process -FilePath (Join-Path $env:SystemRoot 'explorer.exe') -ArgumentList "`"$program`"" } # (az asztaltól: rendszergazdai jog nélkül)

# ---- segédek ----

function SzovegIr([string]$fajl, [string]$szoveg) { [IO.File]::WriteAllText($fajl, $szoveg, (New-Object Text.UTF8Encoding $false)) }
function JsonOlvas([string]$fajl) { if (Test-Path -LiteralPath $fajl) { [IO.File]::ReadAllText($fajl) | ConvertFrom-Json } }

# Mit találtunk itt a telepítés előtt: az eltávolító ebből állít vissza.
function Emlek { $m = JsonOlvas (Join-Path $Program 'visszaallitas.json'); if ($m) { $m } else { New-Object PSObject } }
function Emlekezz([string]$nev, $ertek) {
  $m = Emlek
  if ($m.PSObject.Properties[$nev]) { return } # (az első állapot számít, nem a mi későbbi futásunké)
  $m | Add-Member -NotePropertyName $nev -NotePropertyValue $ertek
  SzovegIr (Join-Path $Program 'visszaallitas.json') ($m | ConvertTo-Json -Depth 5)
}

function NodeKeres {
  $helyek = @()
  if ($env:ProgramFiles) { $helyek += Join-Path $env:ProgramFiles 'nodejs\node.exe' }
  $talalt = Get-Command node.exe -ErrorAction SilentlyContinue
  if ($talalt) { $helyek += $talalt.Source }
  foreach ($h in $helyek) {
    if (-not (Test-Path -LiteralPath $h)) { continue }
    if ($env:USERPROFILE -and $h.StartsWith($env:USERPROFILE, [StringComparison]::OrdinalIgnoreCase)) { continue } # (a szolgáltatás oda nem lát be)
    $r = Futtat $h @('--version')
    if ($r.kod -eq 0 -and $r.szoveg -match '^v(\d+)\.' -and [int]$Matches[1] -ge 22) { return $h }
  }
}

function Jogok([string]$mappa, [string[]]$kinek, [bool]$orokol = $false) {
  $p = @($mappa, '/inheritance:r', '/grant:r') + $kinek + @('/Q')
  Rendszer 'icacls.exe' $p | Out-Null
}

# Az sshd_config a mi részünk nélkül: pontosan az, ami előttünk volt.
function SshNelkulunk([string]$szoveg) {
  $minta = '(?ms)^' + [regex]::Escape($Jel[0]) + '\r?\n.*?^' + [regex]::Escape($Jel[1]) + '\r?\n?'
  [regex]::Replace($szoveg, $minta, '')
}
function SshVelunk([string]$szoveg, [bool]$csakMi) {
  $tiszta = SshNelkulunk $szoveg
  $sor = if ($tiszta -match "`r`n") { "`r`n" } else { "`n" }
  $elore = ''
  if ($csakMi) { # (ezt a kiszolgálót mi kapcsoltuk be: más fiók és jelszó ne nyíljon meg vele a hálózat felé)
    $elore = (@($Jel[0], "AllowUsers $Fiok", 'PasswordAuthentication no', $Jel[1]) -join $sor) + $sor
  }
  if ($tiszta -ne '' -and -not $tiszta.EndsWith("`n")) { $kozte = $sor } else { $kozte = '' }
  $kulcsok = (Join-Path $Program 'authorized_keys').Replace('\', '/')
  $veg = @($Jel[0], "Match User $Fiok", '    AuthenticationMethods publickey', "    AuthorizedKeysFile $kulcsok", "    ForceCommand $(Join-Path $Program 'bridge.cmd')",
    '    PermitTTY no', '    AllowTcpForwarding no', '    AllowAgentForwarding no', $Jel[1]) -join $sor
  $elore + $tiszta + $kozte + $veg + $sor
}

function SshCsere([string]$uj) {
  $proba = "$SshBeallitas.zeylu-proba"
  SzovegIr $proba $uj
  try {
    $baj = SshJo $proba
    if ($baj) { throw $baj }
    $mentes = "$SshBeallitas.zeylu-elott"
    if (-not (Test-Path -LiteralPath $mentes)) { Copy-Item -LiteralPath $SshBeallitas -Destination $mentes }
    SzovegIr $SshBeallitas $uj # (a fájl jogai maradnak)
  } finally { Remove-Item -LiteralPath $proba -Force -ErrorAction SilentlyContinue }
  Restart-Service -Name sshd
}

function GepFajta {
  $g = Get-CimInstance Win32_ComputerSystem
  if ("$($g.Manufacturer) $($g.Model)" -match 'Virtual|VMware|QEMU|KVM|Xen|Parallels|innotek') { 'virtual' } else { 'physical' }
}

# ---- a lépések: mi ez, megvan-e, hogyan készül, hogyan tűnik el ----

$Lepesek = @(
  @{ nev = 'Node.js 22 vagy újabb'; mit = 'A futtató ezzel működik. Ha hiányzik, a Microsoft winget telepítőjével tesszük fel (a licencet te fogadod el).'
    megvan = { [bool](NodeKeres) }
    tesz = {
      if (-not (Get-Command winget.exe -ErrorAction SilentlyContinue)) { throw 'Nincs winget ezen a gépen. Töltsd le a Node.js LTS telepítőjét innen: https://nodejs.org, majd indítsd újra ezt a telepítőt.' }
      & winget.exe install --id OpenJS.NodeJS.LTS --exact --source winget --scope machine | Out-Host
    }
    vissza = { }
  },
  @{ nev = "Külön fiók a kapcsolatnak ($Fiok)"; mit = 'Szokásos jogú helyi fiók, amelybe csak a jóváhagyott Mac kulcsával, csak SSH-n lehet belépni. A jelszava véletlen, senki nem ismeri, és a bejelentkezőképernyőn nem látszik.'
    megvan = { [bool](FiokSid) }
    tesz = {
      $bajtok = New-Object byte[] 48
      $veletlen = [Security.Cryptography.RandomNumberGenerator]::Create()
      $veletlen.GetBytes($bajtok)
      $jelszo = New-Object Security.SecureString
      foreach ($c in ([Convert]::ToBase64String($bajtok) + 'aA1!').ToCharArray()) { $jelszo.AppendChar($c) }
      New-LocalUser -Name $Fiok -Password $jelszo -PasswordNeverExpires -UserMayNotChangePassword -AccountNeverExpires -Description 'Zeylu fejlesztői kapcsolat, csak SSH' | Out-Null
      Add-LocalGroupMember -SID 'S-1-5-32-545' -Member $Fiok
      RegiszterIr 'HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon\SpecialAccounts\UserList' $Fiok 0 'DWord'
    }
    vissza = {
      $sid = FiokSid
      if ($sid) {
        Get-CimInstance Win32_UserProfile | Where-Object { $_.SID -eq $sid } | Remove-CimInstance
        Remove-LocalUser -Name $Fiok
      }
      RegiszterTorol 'HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon\SpecialAccounts\UserList' $Fiok
    }
  },
  @{ nev = 'A program, a projektek és az engedélyek'; mit = "A $Gyoker mappába kerül: a program részét csak rendszergazda írhatja. Itt döntöd el, mit engedsz a Macnek."
    megvan = {
      $p = JsonOlvas (Join-Path $Program 'policy.json')
      $kell = @('ZeyluFejlesztoi.exe', 'zeylu-job.exe', 'bridge.cmd', 'authorized_keys') | ForEach-Object { Join-Path $Program $_ }
      [bool]($p -and $p.version -eq 1 -and -not ($kell | Where-Object { -not (Test-Path -LiteralPath $_) }) -and -not (ProgramElter))
    }
    tesz = { ProgramMasol }
    vissza = { }
  },
  @{ nev = 'A futtató szolgáltatás'; mit = "A $Szolgaltatas szolgáltatás saját, szűk jogú fiókkal fut (NT SERVICE\$Szolgaltatas): nem rendszergazda, a te mappáidat és az asztalodat nem éri el."
    megvan = { $s = Get-Service -Name $Szolgaltatas -ErrorAction SilentlyContinue; [bool]($s -and $s.Status -eq 'Running') -and (Felel) -eq '' }
    tesz = {
      if (-not (Get-Service -Name $Szolgaltatas -ErrorAction SilentlyContinue)) {
        New-Service -Name $Szolgaltatas -BinaryPathName "`"$(Join-Path $Program 'ZeyluFejlesztoi.exe')`" --service `"$(NodeKeres)`"" -DisplayName 'Zeylu fejlesztői futtató' -Description 'A jóváhagyott Mac fejlesztői feladatait futtatja, rendszergazdai jog nélkül.' -StartupType Automatic | Out-Null
      }
      Rendszer 'sc.exe' @('config', $Szolgaltatas, 'obj=', "NT SERVICE\$Szolgaltatas") | Out-Null
      # (csak ennyi különleges joga marad: a mappákon átlát – más nevében nem léphet fel)
      Rendszer 'sc.exe' @('privs', $Szolgaltatas, 'SeChangeNotifyPrivilege') | Out-Null
      Rendszer 'sc.exe' @('failure', $Szolgaltatas, 'reset=', '86400', 'actions=', 'restart/5000/restart/30000/restart/60000') | Out-Null
      Rendszer 'sc.exe' @('failureflag', $Szolgaltatas, '1') | Out-Null
      JogokBeallit
      Restart-Service -Name $Szolgaltatas
      for ($i = 0; $i -lt 40; $i++) { $baj = Felel; if ($baj -eq '') { return }; Start-Sleep -Milliseconds 500 }
      throw "A szolgáltatás elindult, de nem felel: $baj (napló: $(Join-Path $Adat 'szolgaltatas.log'))"
    }
    vissza = {
      if (Get-Service -Name $Szolgaltatas -ErrorAction SilentlyContinue) {
        Stop-Service -Name $Szolgaltatas -Force
        Rendszer 'sc.exe' @('delete', $Szolgaltatas) | Out-Null
      }
    }
  },
  @{ nev = 'OpenSSH-kiszolgáló'; mit = 'A Windows saját SSH-kiszolgálója. Ha eddig nem volt bekapcsolva, ezután is csak a zeylu-dev fiókot engedi be, kulccsal. Ha már használtad, a beállításaid megmaradnak. A kiszolgáló újraindul: a most élő SSH-kapcsolatok megszakadhatnak.'
    megvan = {
      $s = Get-Service -Name sshd -ErrorAction SilentlyContinue
      [bool]($s -and $s.Status -eq 'Running' -and (Test-Path -LiteralPath $SshBeallitas) -and ([IO.File]::ReadAllText($SshBeallitas) -ceq (SshVelunk ([IO.File]::ReadAllText($SshBeallitas)) ([bool](Emlek).sshMienk))))
    }
    tesz = {
      $s = Get-Service -Name sshd -ErrorAction SilentlyContinue
      if (-not $s) {
        Emlekezz 'sshTelepitettuk' $true
        Emlekezz 'sshMienk' $true
        Ir '  A Windows most letölti és telepíti az OpenSSH-kiszolgálót (néhány perc is lehet).'
        Add-WindowsCapability -Online -Name 'OpenSSH.Server~~~~0.0.1.0' | Out-Null
        $s = Get-Service -Name sshd
      } else {
        Emlekezz 'sshTelepitettuk' $false
        Emlekezz 'sshMienk' ([string]$s.StartType -ne 'Automatic' -and $s.Status -ne 'Running')
        Emlekezz 'sshIndulas' ([string]$s.StartType)
        Emlekezz 'sshFutott' ($s.Status -eq 'Running')
      }
      # (az alapszabály bárhonnan beenged: mielőtt a kiszolgáló először elindul, a miénk lép a helyére)
      if ((Emlek).sshMienk) { TuzfalAlap $false }
      TuzfalSajat
      Set-Service -Name sshd -StartupType Automatic
      if (-not (Test-Path -LiteralPath $SshBeallitas)) { Start-Service -Name sshd } # (az első indulás írja meg a beállításait és a gép kulcsait)
      for ($i = 0; $i -lt 20 -and -not (Test-Path -LiteralPath $SshBeallitas); $i++) { Start-Sleep -Milliseconds 500 }
      SshCsere (SshVelunk ([IO.File]::ReadAllText($SshBeallitas)) ([bool](Emlek).sshMienk))
    }
    vissza = {
      $m = Emlek
      if ((Test-Path -LiteralPath $SshBeallitas) -and (Get-Service -Name sshd -ErrorAction SilentlyContinue)) {
        $most = [IO.File]::ReadAllText($SshBeallitas)
        $nelkul = SshNelkulunk $most
        if ($nelkul -cne $most) { SshCsere $nelkul }
      }
      Remove-NetFirewallRule -Name $Tuzfalszabaly -ErrorAction SilentlyContinue
      if ($m.sshMienk) {
        TuzfalAlap $true
        if ($m.sshTelepitettuk) {
          Stop-Service -Name sshd -Force -ErrorAction SilentlyContinue
          if (Kerdez 'Az OpenSSH-kiszolgálót ez a telepítő tette fel. Eltávolítsam?' $true) { Remove-WindowsCapability -Online -Name 'OpenSSH.Server~~~~0.0.1.0' | Out-Null } else { Set-Service -Name sshd -StartupType Manual }
        } else {
          if (-not $m.sshFutott) { Stop-Service -Name sshd -Force -ErrorAction SilentlyContinue }
          if ($m.sshIndulas) { Set-Service -Name sshd -StartupType $m.sshIndulas }
        }
      }
      Remove-Item -LiteralPath "$SshBeallitas.zeylu-elott" -Force -ErrorAction SilentlyContinue
    }
  },
  @{ nev = 'Látható jelzés a te asztalodon'; mit = 'Bejelentkezéskor elindul a kis fejlesztői ablak: mutatja, ki csatlakozik és mi fut, és egy kattintással leállítja.'
    megvan = { (RegiszterOlvas "HKEY_USERS\$Tulajdonos\Software\Microsoft\Windows\CurrentVersion\Run" 'ZeyluFejlesztoi') -eq (Inditosor) }
    tesz = {
      RegiszterIr "HKEY_USERS\$Tulajdonos\Software\Microsoft\Windows\CurrentVersion\Run" 'ZeyluFejlesztoi' (Inditosor)
      InditTulajdonoskent (Join-Path $Program 'ZeyluFejlesztoi.exe')
    }
    vissza = {
      RegiszterTorol "HKEY_USERS\$Tulajdonos\Software\Microsoft\Windows\CurrentVersion\Run" 'ZeyluFejlesztoi'
      $itt = Join-Path $Program 'ZeyluFejlesztoi.exe'
      Get-Process -Name ZeyluFejlesztoi -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $itt } | Stop-Process -Force
    }
  }
)

function Inditosor { "`"$(Join-Path $Program 'ZeyluFejlesztoi.exe')`" --hatter" }

# "" ha a futtató válaszol, különben a baja
function Felel {
  $node = NodeKeres
  if (-not $node) { return 'nincs Node.js' }
  $r = Futtat $node @((Join-Path $Program 'runner\main.mjs'), 'hello', $Adat)
  if ($r.kod -eq 0) { '' } else { $r.szoveg }
}

function TuzfalSajat {
  Remove-NetFirewallRule -Name $Tuzfalszabaly -ErrorAction SilentlyContinue
  New-NetFirewallRule -Name $Tuzfalszabaly -DisplayName 'Zeylu fejlesztői kapcsolat (SSH)' -Direction Inbound -Action Allow -Protocol TCP -LocalPort 22 -RemoteAddress $Halozat -Program (SshProgram) | Out-Null
}
function TuzfalAlap([bool]$be) {
  $szabaly = Get-NetFirewallRule -Name 'OpenSSH-Server-In-TCP' -ErrorAction SilentlyContinue
  if (-not $szabaly) { return }
  if (-not $be) { Emlekezz 'tuzfalAlap' ([string]$szabaly.Enabled) }
  if ($be -and [string](Emlek).tuzfalAlap -ne 'True') { return }
  Set-NetFirewallRule -Name 'OpenSSH-Server-In-TCP' -Enabled $(if ($be) { 'True' } else { 'False' })
}

# A csomag fájljai, amelyek mások, mint a telepítettek (frissítésnél ezek cserélődnek).
function ProgramElter {
  if (-not $Csomag) { return @() }
  $parok = @(Get-ChildItem -LiteralPath (Join-Path $Csomag 'runner') -File | ForEach-Object { @{ honnan = $_.FullName; hova = Join-Path (Join-Path $Program 'runner') $_.Name } })
  foreach ($n in 'ZeyluFejlesztoi.exe', 'zeylu-job.exe') { $parok += @{ honnan = Join-Path $Csomag $n; hova = Join-Path $Program $n } }
  @($parok | Where-Object { -not (Test-Path -LiteralPath $_.hova) -or (Get-FileHash -LiteralPath $_.honnan).Hash -ne (Get-FileHash -LiteralPath $_.hova).Hash })
}

function ProgramMasol {
  $b = JsonOlvas (Join-Path $Csomag 'beallitas.json')
  if (-not $b -or $b.version -ne 1 -or $b.publicKey -notmatch '^ssh-ed25519 [A-Za-z0-9+/=]{60,120}( [\w@.-]{1,80})?$') { throw 'A csomag beallitas.json fájlja hiányzik vagy hibás. Készítsd el újra a Macen.' }
  # (a futó program a saját fájljait fogja)
  Stop-Service -Name $Szolgaltatas -Force -ErrorAction SilentlyContinue
  $itt = Join-Path $Program 'ZeyluFejlesztoi.exe'
  Get-Process -Name ZeyluFejlesztoi -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $itt } | Stop-Process -Force
  foreach ($m in $Program, (Join-Path $Program 'runner'), $Adat, (Join-Path $Adat 'desk')) { New-Item -ItemType Directory -Path $m -Force | Out-Null }
  foreach ($p in (ProgramElter)) { Copy-Item -LiteralPath $p.honnan -Destination $p.hova -Force }
  foreach ($f in Get-ChildItem -LiteralPath (Join-Path $Program 'runner') -File) { if (-not (Test-Path -LiteralPath (Join-Path (Join-Path $Csomag 'runner') $f.Name))) { Remove-Item -LiteralPath $f.FullName -Force } }

  $regi = JsonOlvas (Join-Path $Program 'policy.json')
  Ir ''
  Ir "  A csomag ezt a Macet ismeri: $($b.macName)" 'White'
  Ir "  A kulcsa: $($b.publicKey)"
  $projektek = @(foreach ($p in $b.projects) {
    if ($p.id -notmatch '^[a-z0-9][a-z0-9-]{0,40}$') { continue }
    if (Kerdez "  Dolgozhat a(z) '$($p.name)' projekten ezen a gépen?") { @{ id = [string]$p.id; name = [string]$p.name; recipe = [string]$p.recipe } }
  })
  if (-not $projektek.Count) { throw 'Egyetlen projektet sem engedélyeztél, így nincs mit telepíteni.' }
  $build = Kerdez '  Átmásolhatja a forrást, fordíthat és futtathatja a teszteket?'
  $ps = Kerdez '  Futtathat PowerShell-parancsot, ha előtte mindegyiket jóváhagyod a Macen?'
  $cmd = Kerdez '  Futtathat CMD-parancsot, ugyanígy jóváhagyva?'
  $asztal = Kerdez '  Indíthat kép- és hangpróbát az asztalodon? (Ezen felül minden alkalommal neked kell bekapcsolnod a kis ablakban.)'
  $labor = $false
  if ((GepFajta) -eq 'virtual' -or $regi.allow.driverLab) { $labor = Kerdez '  Ez egy külön, mentett, visszaállítható labor illesztőprogram-próbákhoz?' $false }
  $nap = Beker '  Hány napig érvényes az engedély? (0: amíg vissza nem vonod)' '0'
  $id = if ($regi.machineId) { [string]$regi.machineId } else { 'gep-' + [guid]::NewGuid().ToString('N').Substring(0, 12) }
  $policy = [ordered]@{
    version = 1; machineId = $id; machineName = (Beker '  Milyen néven lásd ezt a gépet a Macen?' $(if ($regi.machineName) { [string]$regi.machineName } else { $env:COMPUTERNAME })); kind = (GepFajta)
    allow = [ordered]@{ sync = $build; build = $build; test = $build; powershell = $ps; cmd = $cmd; desktop = $asztal; driverLab = $labor }
    projects = $projektek; limits = [ordered]@{ jobMinutes = 120; logMB = 48; runsGB = 10; freeGB = 10 }
    helper = (Join-Path $Program 'zeylu-job.exe')
  }
  if ([int]$nap -gt 0) { $policy.until = [DateTime]::UtcNow.AddDays([int]$nap).ToString('yyyy-MM-ddTHH:mm:ssZ') }
  SzovegIr (Join-Path $Program 'policy.json') ($policy | ConvertTo-Json -Depth 6)
  # (a kulcs csak a futtató hídját indíthatja: se héj, se fájlátvitel, se átirányított port)
  SzovegIr (Join-Path $Program 'authorized_keys') "restrict $($b.publicKey)`n"
  SzovegIr (Join-Path $Program 'bridge.cmd') "@`"$(NodeKeres)`" `"$(Join-Path $Program 'runner\main.mjs')`" bridge `"$Adat`"`r`n"
}

# Ki mit érhet el. (S-1-5-18: a rendszer, S-1-5-32-544: rendszergazdák, S-1-5-32-545: felhasználók.)
function JogokBeallit {
  $teljes = @('*S-1-5-18:(OI)(CI)F', '*S-1-5-32-544:(OI)(CI)F')
  $sid = SzolgaltatasSid
  $fiokSid = FiokSid
  foreach ($m in 'work', 'runs', 'link', 'desk', 'desk\requests', 'desk\out') { New-Item -ItemType Directory -Path (Join-Path $Adat $m) -Force | Out-Null }
  Jogok $Gyoker ($teljes + '*S-1-5-32-545:RX')
  Jogok $Program ($teljes + '*S-1-5-32-545:(OI)(CI)RX')
  # az adatmappa a futtatóé; a gép tulajdonosa olvashatja, a két program közös mappájába írhat is
  Jogok $Adat ($teljes + "*${sid}:(OI)(CI)M" + "*${Tulajdonos}:(OI)(CI)RX")
  Jogok (Join-Path $Adat 'desk') ($teljes + "*${sid}:(OI)(CI)M" + "*${Tulajdonos}:(OI)(CI)M")
  # a futtató kapujának kulcsa: rajtuk kívül csak az SSH-fiók olvassa
  Jogok (Join-Path $Adat 'link') ($teljes + "*${sid}:(OI)(CI)M" + "*${fiokSid}:(OI)(CI)RX")
  Jogok (Join-Path $Program 'authorized_keys') @('*S-1-5-18:F', '*S-1-5-32-544:F', "*${fiokSid}:R")
  Rendszer 'icacls.exe' @($Program, '/setowner', '*S-1-5-32-544', '/T', '/Q') | Out-Null
}

# ---- mi kell még a fordításhoz (nem előfeltétele a kapcsolatnak) ----

function Eszkozok {
  $pf86 = ${env:ProgramFiles(x86)}
  $vswhere = Join-Path $pf86 'Microsoft Visual Studio\Installer\vswhere.exe'
  $vs = if (Test-Path -LiteralPath $vswhere) { & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
  @(
    @{ nev = 'Visual Studio Build Tools (C++), kb. 7 GB'; megvan = [bool]$vs; winget = @('Microsoft.VisualStudio.2022.BuildTools', '--override', '--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended') },
    @{ nev = 'Git'; megvan = [bool](Get-Command git.exe -ErrorAction SilentlyContinue); winget = @('Git.Git', '--scope', 'machine') },
    @{ nev = 'NSIS (a telepítő készítéséhez)'; megvan = (Test-Path -LiteralPath (Join-Path $pf86 'NSIS\makensis.exe')); winget = @('NSIS.NSIS', '--scope', 'machine') }
  )
}

function Fordithato {
  Ir ''
  Ir 'A fordításhoz szükséges programok' 'White'
  foreach ($e in Eszkozok) {
    if ($e.megvan) { Ir "  rendben    $($e.nev)" 'Green'; continue }
    Ir "  hiányzik   $($e.nev)" 'Yellow'
    if (-not (Get-Command winget.exe -ErrorAction SilentlyContinue)) { continue }
    if (Kerdez '  Telepítsem most a winget segítségével? A licencet te fogadod el.') { $p = @('install', '--id') + $e.winget + @('--exact', '--source', 'winget'); & winget.exe @p | Out-Host }
  }
}

# ---- a menet ----

function Allapot($lepes) { try { [bool](& $lepes.megvan) } catch { $false } }

function Ellenoriz {
  $jo = $true
  foreach ($l in $Lepesek) {
    $van = Allapot $l
    Ir ("  {0} {1}" -f $(if ($van) { 'rendben   ' } else { 'hiányzik  ' }), $l.nev) $(if ($van) { 'Green' } else { 'Yellow' })
    $jo = $jo -and $van
  }
  $jo
}

function Cimek {
  Ir ''
  Ir 'Ezt add meg a Macen a varázslóban:' 'White'
  Ir "  Gépnév: $env:COMPUTERNAME"
  foreach ($a in Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue) {
    if ($a.IPAddress -match '^(127\.|169\.254\.)') { continue }
    Ir "  Cím:    $($a.IPAddress)  ($($a.InterfaceAlias))"
  }
  $r = Futtat (Join-Path (Split-Path (SshProgram)) 'ssh-keygen.exe') @('-lf', (Join-Path $SshMappa 'ssh_host_ed25519_key.pub'))
  if ($r.szoveg -match 'SHA256:\S+') { Ir "  A gép ujjlenyomata: $($Matches[0])" 'Cyan'; Ir '  A Mac ugyanezt kell mutassa. Ha eltér, ne fogadd el.' }
}

function Telepit {
  foreach ($l in $Lepesek) {
    Ir ''
    Ir $l.nev 'White'
    if (Allapot $l) { Ir '  rendben, nincs teendő' 'Green'; continue }
    Ir "  $($l.mit)"
    if (-not (Kerdez '  Mehet?')) { Ir '  Kihagyva. A telepítés itt megáll; az eddigieket az Eltavolitas.cmd visszavonja.' 'Yellow'; return $false }
    & $l.tesz
    if (-not (Allapot $l)) { throw "Ez a lépés nem sikerült: $($l.nev)" }
    Ir '  kész' 'Green'
  }
  $true
}

function Eltavolit {
  $rev = @($Lepesek)
  [array]::Reverse($rev)
  foreach ($l in $rev) {
    try { & $l.vissza; Ir "  visszaállítva: $($l.nev)" 'Green' } catch { Ir "  nem sikerült: $($l.nev) – $($_.Exception.Message)" 'Red'; $script:Bajok++ }
  }
  if ((Test-Path -LiteralPath $Gyoker) -and -not $script:Bajok) {
    if (Kerdez "Törölhetem a $Gyoker mappát is? Ebben vannak az átmásolt források, a fordítások és a naplók.") { Remove-Item -LiteralPath $Gyoker -Recurse -Force; Ir "  törölve: $Gyoker" 'Green' }
  }
}

if ($CsakBetolt) { return }

if ($env:OS -ne 'Windows_NT') { throw 'Ez a telepítő Windowsra való.' }
Helyek (Join-Path $env:SystemDrive 'ZeyluDev') (Join-Path $env:ProgramData 'ssh')
if (-not $Csomag) { $Csomag = $PSScriptRoot }
if (-not $Tulajdonos) { $Tulajdonos = SajatSid }
if ($Tulajdonos -notmatch '^S-1-\d+(-\d+)+$') { throw 'Hibás tulajdonos.' }
if (-not (Rendszergazda)) {
  # (a te fiókod marad a gép tulajdonosa akkor is, ha a Windows egy másik rendszergazda jelszavát kéri)
  Ir 'A telepítéshez a Windows most rendszergazdai jóváhagyást kér.'
  $p = "-NoLogo -NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Tulajdonos $Tulajdonos -Csomag `"$Csomag`""
  if ($Ellenorzes) { $p += ' -Ellenorzes' }
  if ($Eltavolitas) { $p += ' -Eltavolitas' }
  Start-Process -FilePath (Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe') -Verb RunAs -Wait -ArgumentList $p
  exit
}
$Bajok = 0
$kod = 0
try {
  if ($Ellenorzes) { Ir 'Mi van a helyén?' 'White'; if (Ellenoriz) { Cimek } else { $kod = 1 } }
  elseif ($Eltavolitas) { if (Kerdez 'Visszavonja a Mac hozzáférését, és visszaállítja, amit a telepítő változtatott. Mehet?') { Eltavolit; $kod = $Bajok } }
  else {
    if ([Environment]::OSVersion.Version.Build -lt 17763 -or -not [Environment]::Is64BitOperatingSystem) { throw '64 bites Windows 10 (1809) vagy újabb kell.' }
    Ir 'Zeylu fejlesztői tesztgép' 'White'
    Ir 'Ezután a kiválasztott Maced ezen a gépen tud fordítani és tesztelni. Bármikor visszavonhatod: Eltavolitas.cmd.'
    if (Telepit) { Fordithato; Cimek; Ir ''; Ir 'Kész. A kis fejlesztői ablak az óra mellett ezután mindig mutatja, ki csatlakozik.' 'Green' } else { $kod = 1 }
  }
} catch {
  Ir ''
  Ir "Hiba: $($_.Exception.Message)" 'Red'
  $kod = 1
}
Read-Host 'Nyomj Entert a bezáráshoz' | Out-Null
exit $kod
