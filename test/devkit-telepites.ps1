# The setup of the test computer (devkit/windows/Telepites.ps1) against a Windows made of a few tables: every change it
# makes is seen here, and must be gone after the removal. Run by devkit-windows.test.js with whatever PowerShell there is.
param([string]$Node, [string]$Folder)
$ErrorActionPreference = 'Stop'
$script:failed = 0
function Check([bool]$ok, [string]$what) { if ($ok) { "ok    $what" } else { "HIBA  $what"; $script:failed++ } }

if (-not $env:SystemRoot) { $env:SystemRoot = Join-Path $Folder 'Windows' }
$env:COMPUTERNAME = 'TESZTGEP'
. (Join-Path $PSScriptRoot '../devkit/windows/Telepites.ps1') -CsakBetolt
$tulaj = 'S-1-5-21-1-2-3-1001'

# ---- the Windows of tables ----
function Fresh([string]$name, [string]$ssh, [string]$config) {
  $dir = Join-Path $Folder $name
  $script:W = @{ users = @{}; services = @{}; rules = @{}; registry = @{}; acls = [ordered]@{}; processes = @(); capability = $false; changes = 0; questions = @(); told = @(); sshBad = ''; explorer = @(); profiles = @(); restarted = @() }
  Helyek (Join-Path $dir 'ZeyluDev') (Join-Path $dir 'ssh')
  New-Item -ItemType Directory -Path $SshMappa -Force | Out-Null
  if ($ssh) {
    $W.capability = $true
    $W.services['sshd'] = @{ Status = $ssh; StartType = $(if ($ssh -eq 'Running') { 'Automatic' } else { 'Manual' }) }
    $W.rules['OpenSSH-Server-In-TCP'] = @{ Enabled = 'True'; RemoteAddress = 'Any' }
    if ($config) { [IO.File]::WriteAllText($SshBeallitas, $config) }
  }
  $script:Tulajdonos = $tulaj
  $script:Csomag = Join-Path $dir 'csomag'
  New-Item -ItemType Directory -Path (Join-Path $Csomag 'runner') -Force | Out-Null
  foreach ($f in 'ZeyluFejlesztoi.exe', 'zeylu-job.exe') { [IO.File]::WriteAllText((Join-Path $Csomag $f), "program $f") }
  foreach ($f in Get-ChildItem (Join-Path $PSScriptRoot '../devkit/runner') -Filter *.mjs) { Copy-Item $f.FullName (Join-Path $Csomag 'runner') }
  Package @{}
  $script:Answers = @{}
  $script:Bajok = 0
}
function Package($more) {
  $b = @{ version = 1; publicKey = 'ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIPp0c2ltdWxhY2lvLWt1bGNzLW5lbS1pZ2F6aS1rdWxjcw== zeylu-dev'; macName = 'Proba-Mac'; projects = @(@{ id = 'zeylu'; name = 'Zeylu'; recipe = 'zeylu' }) }
  foreach ($k in $more.Keys) { $b[$k] = $more[$k] }
  [IO.File]::WriteAllText((Join-Path $Csomag 'beallitas.json'), ($b | ConvertTo-Json -Depth 5))
}
function Changed { $W.changes++ }
function Snapshot { ($W.users.Keys | Sort-Object) + ($W.services.Keys | Sort-Object | ForEach-Object { "$_ $($W.services[$_].Status) $($W.services[$_].StartType)" }) + ($W.rules.Keys | Sort-Object | ForEach-Object { "$_ $($W.rules[$_].Enabled)" }) + ($W.registry.Keys | Sort-Object | ForEach-Object { "$_=$($W.registry[$_])" }) + "$($W.capability)" -join "`n" }

function Ir([string]$szoveg, [string]$szin = 'Gray') { $W.told += $szoveg }
function Kerdez([string]$kerdes, [bool]$alap = $true) {
  $W.questions += $kerdes.Trim()
  foreach ($k in $Answers.Keys) { if ($kerdes -like "*$k*") { return $Answers[$k] } }
  $alap
}
function Beker([string]$kerdes, [string]$alap) { foreach ($k in $Answers.Keys) { if ($kerdes -like "*$k*") { return $Answers[$k] } }; $alap }
function Rendszer([string]$nev, [string[]]$p) {
  if ($nev -eq 'icacls.exe') { if ($p[1] -eq '/inheritance:r') { $W.acls[$p[0]] = $p[3..($p.Count - 2)] }; return '' }
  if ($nev -ne 'sc.exe') { throw "ismeretlen: $nev" }
  switch ($p[0]) {
    'showsid' { return "NAME: $($p[1])`r`nSERVICE SID: S-1-5-80-11-22-33-44-55" }
    'config' { $W.services[$p[1]].Account = $p[3] }
    'privs' { $W.services[$p[1]].Privileges = $p[2] }
    'delete' { $W.services.Remove($p[1]) }
  }
  Changed
}
function RegiszterOlvas([string]$k, [string]$n) { $W.registry["$k|$n"] }
function RegiszterIr([string]$k, [string]$n, $v, [string]$t = 'String') { $W.registry["$k|$n"] = $v; Changed }
function RegiszterTorol([string]$k, [string]$n) { $W.registry.Remove("$k|$n") }
function NodeKeres { $Node }
function SshJo([string]$f) { if ($W.sshBad) { return $W.sshBad }; if ([IO.File]::ReadAllText($f) -match '(?m)^Match') { '' } else { '' } }
function Futtat([string]$program, [string[]]$p) {
  if ($p[1] -eq 'hello') { $s = $W.services['ZeyluDevRunner']; if ($s -and $s.Status -eq 'Running' -and $W.acls[$Adat]) { return @{ kod = 0; szoveg = '{}' } } else { return @{ kod = 1; szoveg = 'A futtató nem fut.' } } }
  @{ kod = 0; szoveg = '256 SHA256:abcDEF proba (ED25519)' }
}
function InditTulajdonoskent([string]$program) { $W.explorer += $program }
function GepFajta { 'physical' }
function Start-Sleep {}
function Get-LocalUser { param($Name) if ($W.users[$Name]) { [pscustomobject]@{ Name = $Name; SID = [pscustomobject]@{ Value = 'S-1-5-21-1-2-3-1050' } } } }
function New-LocalUser { param($Name, $Password, [switch]$PasswordNeverExpires, [switch]$UserMayNotChangePassword, [switch]$AccountNeverExpires, $Description)
  if ($Password.Length -lt 40) { throw 'gyenge jelszó' }; if ($Description.Length -gt 48) { throw 'túl hosszú leírás' }; $W.users[$Name] = @{ Groups = @() }; Changed }
function Add-LocalGroupMember { param($SID, $Member) $W.users[$Member].Groups += $SID; Changed }
function Remove-LocalUser { param($Name) $W.users.Remove($Name) }
function Get-CimInstance { param($ClassName) if ($ClassName -eq 'Win32_UserProfile') { $W.profiles } }
function Remove-CimInstance { param([Parameter(ValueFromPipeline)]$InputObject) process { if ($InputObject) { $W.profiles = @($W.profiles | Where-Object { $_.SID -ne $InputObject.SID }) } } }
function Get-Service { param($Name, $ErrorAction) if ($W.services[$Name]) { [pscustomobject]@{ Name = $Name; Status = $W.services[$Name].Status; StartType = $W.services[$Name].StartType } } }
function New-Service { param($Name, $BinaryPathName, $DisplayName, $Description, $StartupType) $W.services[$Name] = @{ Status = 'Stopped'; StartType = $StartupType; Path = $BinaryPathName }; Changed }
function Set-Service { param($Name, $StartupType) $W.services[$Name].StartType = $StartupType; Changed }
function Start-Service { param($Name)
  $W.services[$Name].Status = 'Running'; Changed
  if ($Name -eq 'sshd') { # (what is open to the network at its first start?)
    $W.openAtStart = @($W.rules.Values | Where-Object { $_.Enabled -eq 'True' -and $_.RemoteAddress -eq 'Any' }).Count
    if (-not (Test-Path $SshBeallitas)) { [IO.File]::WriteAllText($SshBeallitas, "#Port 22`r`nAuthorizedKeysFile`t.ssh/authorized_keys`r`n`r`nMatch Group administrators`r`n       AuthorizedKeysFile __PROGRAMDATA__/ssh/administrators_authorized_keys`r`n") }
  } }
function Stop-Service { param($Name, [switch]$Force, $ErrorAction) if ($W.services[$Name]) { $W.services[$Name].Status = 'Stopped' } }
function Restart-Service { param($Name) Start-Service -Name $Name; $W.restarted += $Name }
function Add-WindowsCapability { param([switch]$Online, $Name) $W.capability = $true; $W.services['sshd'] = @{ Status = 'Stopped'; StartType = 'Manual' }; $W.rules['OpenSSH-Server-In-TCP'] = @{ Enabled = 'True'; RemoteAddress = 'Any' }; Changed }
function Remove-WindowsCapability { param([switch]$Online, $Name) $W.capability = $false; $W.services.Remove('sshd'); $W.rules.Remove('OpenSSH-Server-In-TCP') }
function Get-NetFirewallRule { param($Name, $ErrorAction) if ($W.rules[$Name]) { [pscustomobject]@{ Name = $Name; Enabled = $W.rules[$Name].Enabled } } }
function New-NetFirewallRule { param($Name, $DisplayName, $Direction, $Action, $Protocol, $LocalPort, $RemoteAddress, $Program) $W.rules[$Name] = @{ Enabled = 'True'; RemoteAddress = $RemoteAddress; Port = $LocalPort; Program = $Program }; Changed }
function Set-NetFirewallRule { param($Name, $Enabled) $W.rules[$Name].Enabled = $Enabled; Changed }
function Remove-NetFirewallRule { param($Name, $ErrorAction) $W.rules.Remove($Name) }
function Get-Process { param($Name, $ErrorAction) $W.processes }

# ---- a computer without an SSH server ----
Fresh 'ures' '' ''
$before = Snapshot
Check (Telepit) 'üres gépen végigmegy'
Check (Ellenoriz) 'utána minden a helyén'
Check ($W.openAtStart -eq 0) 'az SSH-kiszolgáló első indulásakor nincs mindenhonnan nyitott szabály'
Check (($W.rules['ZeyluDev-SSH'].RemoteAddress -join ',') -eq 'LocalSubnet,100.64.0.0/10' -and $W.rules['OpenSSH-Server-In-TCP'].Enabled -eq 'False') 'a tűzfal csak a helyi hálózatot és a Tailscale-t engedi'
$c = [IO.File]::ReadAllText($SshBeallitas)
Check ($c.StartsWith("# >>> zeylu-dev") -and $c -match "AllowUsers zeylu-dev`r`nPasswordAuthentication no" -and $c -match "PermitTTY no" -and $c -match 'ForceCommand \S+bridge\.cmd') 'a most bekapcsolt SSH csak a zeylu-dev fiókot engedi be'
Check ($W.services['ZeyluDevRunner'].Account -eq 'NT SERVICE\ZeyluDevRunner' -and $W.services['ZeyluDevRunner'].Privileges -eq 'SeChangeNotifyPrivilege') 'a szolgáltatás saját, szűk jogú fiókkal fut'
Check (($W.users['zeylu-dev'].Groups -join ',') -eq 'S-1-5-32-545') 'az SSH-fiók csak a Felhasználók csoport tagja'
$write = { param($path) @($W.acls[$path] | Where-Object { $_ -match 'F$|M$|W' -and $_ -notmatch 'S-1-5-18:|S-1-5-32-544:' }) }
Check ((& $write $Gyoker).Count -eq 0 -and (& $write $Program).Count -eq 0 -and (& $write (Join-Path $Program 'authorized_keys')).Count -eq 0) 'a program részét csak rendszergazda írhatja'
Check (-not (@($W.acls[(Join-Path $Adat 'link')]) -match $tulaj) -and (@($W.acls[(Join-Path $Adat 'link')]) -match 'S-1-5-21-1-2-3-1050:\(OI\)\(CI\)RX')) 'a futtató kulcsát csak az SSH-fiók olvassa'
Check ([IO.File]::ReadAllText((Join-Path $Program 'authorized_keys')).StartsWith('restrict ssh-ed25519 ')) 'a Mac kulcsa korlátozott'
$n = $W.changes
$W.questions = @()
Check ((Telepit) -and $W.changes -eq $n -and $W.questions.Count -eq 0) 'másodszor nem változtat és nem kérdez semmit'
$policy = [IO.File]::ReadAllText((Join-Path $Program 'policy.json'))
"POLICY $(Join-Path $Program 'policy.json')"

# ---- an update of the package keeps the computer's identity ----
$id = ($policy | ConvertFrom-Json).machineId
[IO.File]::AppendAllText((Join-Path (Join-Path $Csomag 'runner') 'wire.mjs'), "`n// uj`n")
[IO.File]::WriteAllText((Join-Path (Join-Path $Program 'runner') 'regi.mjs'), 'x')
Check ((Telepit) -and ([IO.File]::ReadAllText((Join-Path $Program 'policy.json')) | ConvertFrom-Json).machineId -eq $id) 'frissítés után ugyanaz a gépazonosító'
Check (-not (Test-Path (Join-Path (Join-Path $Program 'runner') 'regi.mjs')) -and [IO.File]::ReadAllText((Join-Path (Join-Path $Program 'runner') 'wire.mjs')).EndsWith("// uj`n")) 'a futtató fájljai cserélődtek'

# ---- and away ----
$W.profiles = @([pscustomobject]@{ SID = 'S-1-5-21-1-2-3-1050' }, [pscustomobject]@{ SID = $tulaj })
Eltavolit
Check ((Snapshot) -eq $before -and $Bajok -eq 0) 'az eltávolítás után a gép olyan, mint előtte'
Check (@($W.profiles).Count -eq 1 -and $W.profiles[0].SID -eq $tulaj) 'csak a saját fiókjának mappája tűnt el'
Check (-not (Test-Path $Gyoker)) 'a mappája is eltűnt'

# ---- a computer whose owner uses SSH already ----
$own = "Port 2222`nPasswordAuthentication yes`nMatch User masik`n    X11Forwarding no"
Fresh 'hasznalt' 'Running' $own
$before = Snapshot
Check (Telepit) 'használt SSH mellett is végigmegy'
$c = [IO.File]::ReadAllText($SshBeallitas)
Check ($c.StartsWith($own) -and $c -notmatch 'AllowUsers' -and $W.rules['OpenSSH-Server-In-TCP'].Enabled -eq 'True') 'a meglévő SSH-beállítás és tűzfalszabály megmarad'
Eltavolit
Check ([IO.File]::ReadAllText($SshBeallitas) -ceq "$own`n") 'az eltávolítás a saját részét veszi ki'
Check ((Snapshot) -eq $before) 'az SSH-kiszolgáló ugyanúgy fut, mint előtte'

# ---- what goes wrong ----
Fresh 'hibas' 'Running' $own
$W.sshBad = 'hibás SSH-beállítás: 12. sor'
$why = ''
try { Telepit | Out-Null } catch { $why = $_.Exception.Message }
Check ($why -match '12\. sor' -and [IO.File]::ReadAllText($SshBeallitas) -ceq $own -and $W.restarted -notcontains 'sshd') 'hibás beállítást nem tesz a helyére, és nem indít újra semmit'
Fresh 'nem' 'Running' $own
$Answers['Mehet?'] = $false
Check (-not (Telepit) -and $W.changes -eq 0) 'nemre nem változtat semmit'
Fresh 'projekt' 'Running' $own
$Answers['Dolgozhat'] = $false
$why = ''
try { Telepit | Out-Null } catch { $why = $_.Exception.Message }
Check ($why -match 'Egyetlen projektet sem' -and -not (Test-Path (Join-Path $Program 'policy.json'))) 'projekt nélkül nem ad hozzáférést'
Fresh 'kulcs' 'Running' $own
Package @{ publicKey = "ssh-ed25519 AAAA`ncommand=x ssh-rsa AAAA" }
$why = ''
try { Telepit | Out-Null } catch { $why = $_.Exception.Message }
Check ($why -match 'beallitas\.json') 'hibás kulcsot nem fogad el'
Fresh 'engedely' 'Running' $own
Package @{ projects = @(@{ id = '../../x'; name = 'rossz'; recipe = 'zeylu' }, @{ id = 'zeylu'; name = 'Zeylu'; recipe = 'zeylu' }) }
$Answers['PowerShell'] = $false
$Answers['Hány napig'] = '30'
Telepit | Out-Null
$p = [IO.File]::ReadAllText((Join-Path $Program 'policy.json')) | ConvertFrom-Json
Check (@($p.projects).Count -eq 1 -and $p.projects[0].id -eq 'zeylu') 'hibás projektnevet kihagy'
Check (-not $p.allow.powershell -and $p.allow.cmd -and -not $p.allow.driverLab) 'a válaszok szerint enged'
$days = ([DateTime]::Parse([string]$p.until).ToUniversalTime() - [DateTime]::UtcNow).TotalDays
Check ($days -gt 29.9 -and $days -lt 30.1) 'a megadott napig érvényes'
"POLICY $(Join-Path $Program 'policy.json')"

"$script:failed hiba"
exit $script:failed
