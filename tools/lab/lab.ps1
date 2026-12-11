<#
XRP Ticker lab kit. Runs in Windows PowerShell 5.1 and PowerShell 7.

  powershell -ExecutionPolicy Bypass -File C:\Users\me\xrp-ticker-lab\lab.ps1 <command> -RunId <id> [options]

Every command writes out\<command>.json with run_id, ts, ok and details, and exits
0 on success, 1 on failure. -Evidence <name> also copies that file (and frame.png
or monitor.log when made) to evidence\<name>\.
The Wi-Fi key is never printed or written in plain text.
#>
param(
  [Parameter(Position = 0, Mandatory = $true)][string]$Command,
  [Parameter(Mandatory = $true)][string]$RunId,
  [ValidateSet('factory', 'app')][string]$Image = 'factory',
  [ValidateSet('GET', 'POST')][string]$Method = 'GET',
  [string]$Path = '/api/state',
  [string]$Body = '',
  [string]$Auth = '',
  [string]$File = '',
  [string]$Text = '',
  [int]$Seconds = 30,
  [string]$Port = '',
  [string]$Ip = '',
  [string]$Evidence = '',
  [switch]$Reset
)

$ErrorActionPreference = 'Stop'
$Lab = $PSScriptRoot
$Out = Join-Path $Lab 'out'
$Secrets = Join-Path $Lab 'secrets'
New-Item -ItemType Directory -Force -Path $Out, $Secrets | Out-Null
$EsptoolVersion = '5.7.0'
$script:Py = $null
$ProvisionAfter = 0
if ($PSBoundParameters.ContainsKey('Seconds')) { $ProvisionAfter = $Seconds }

function Now { (Get-Date).ToString('o') }

function Save-Result([string]$Name, [bool]$Ok, $Details) {
  $o = [ordered]@{ run_id = $RunId; ts = (Now); ok = $Ok; command = $Name }
  if ($Details) { foreach ($k in $Details.Keys) { $o[$k] = $Details[$k] } }
  $file = Join-Path $Out "$Name.json"
  ($o | ConvertTo-Json -Depth 12) | Set-Content -Encoding UTF8 -Path $file
  if ($Evidence) {
    $ev = Join-Path (Join-Path $Lab 'evidence') $Evidence
    New-Item -ItemType Directory -Force -Path $ev | Out-Null
    Copy-Item $file (Join-Path $ev "$Name.json") -Force
    foreach ($extra in 'frame.png', 'monitor.log') {
      $p = Join-Path $Out $extra
      if ((Test-Path $p) -and ((Get-Item $p).LastWriteTime -gt (Get-Date).AddMinutes(-2))) { Copy-Item $p (Join-Path $ev $extra) -Force }
    }
  }
  return $Ok
}

function Read-Result([string]$Name) {
  $file = Join-Path $Out "$Name.json"
  if (-not (Test-Path $file)) { return $null }
  return (Get-Content -Raw $file | ConvertFrom-Json)
}

function Refresh-Path {
  $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
}

function Find-Python {
  if ($script:Py) { return $script:Py }
  foreach ($c in @(@('py', '-3'), @('python'))) {
    try {
      $v = & $c[0] $c[1..9] --version 2>&1
      if ($LASTEXITCODE -eq 0 -and "$v" -match 'Python 3\.(\d+)' -and [int]$Matches[1] -ge 10) { $script:Py = $c; return $c }
    } catch {}
  }
  return $null
}

function Invoke-Py([string[]]$PyArgs, [string]$Stdin = $null) {
  $py = Find-Python
  if (-not $py) { throw 'Python 3.10+ not found; run lab.ps1 setup' }
  $all = @()
  if ($py.Count -gt 1) { $all += $py[1..($py.Count - 1)] }
  $all += $PyArgs
  if ($null -ne $Stdin) { $res = $Stdin | & $py[0] @all 2>&1 } else { $res = & $py[0] @all 2>&1 }
  return @{ code = $LASTEXITCODE; text = (($res | ForEach-Object { "$_" }) -join "`n") }
}

function Labser([string[]]$LsArgs, [string]$Stdin = $null) {
  $r = Invoke-Py (@((Join-Path $Lab 'labser.py')) + $LsArgs) $Stdin
  $lastJson = ($r.text -split "`n" | Where-Object { $_.Trim().StartsWith('{') } | Select-Object -Last 1)
  if (-not $lastJson) { return [pscustomobject]@{ ok = $false; error = $r.text } }
  return ($lastJson | ConvertFrom-Json)
}

function Get-LabPort {
  if ($Port) { return $Port }
  $dev = Get-CimInstance Win32_PnPEntity | Where-Object { $_.PNPDeviceID -match 'VID_10C4&PID_EA60' -and $_.Name -match '\((COM\d+)\)' } | Select-Object -First 1
  if ($dev -and $dev.Name -match '\((COM\d+)\)') { return $Matches[1] }
  return $null
}

function Get-DeviceIp {
  if ($Ip) { return $Ip }
  foreach ($n in 'state', 'provision') {
    $r = Read-Result $n
    if ($r) {
      if ($n -eq 'state' -and $r.state -and $r.state.wifi -and $r.state.wifi.ip) { return $r.state.wifi.ip }
      if ($n -eq 'provision' -and $r.ip -and $r.ip -ne 'unchanged') { return $r.ip }
    }
  }
  return $null
}

# ---------- commands ----------

function Cmd-Setup {
  $py = Find-Python
  if (-not $py) {
    winget install -e --id Python.Python.3.12 --silent --accept-package-agreements --accept-source-agreements | Out-Null
    Refresh-Path
    $py = Find-Python
  }
  if (-not $py) { return Save-Result 'setup' $false @{ error = 'Python not found after winget install' } }
  $r = Invoke-Py @('-m', 'pip', 'install', '--user', '--disable-pip-version-check', '-q', "esptool==$EsptoolVersion", 'pyserial')
  $v = Invoke-Py @('-m', 'esptool', 'version')
  return Save-Result 'setup' ($r.code -eq 0 -and $v.code -eq 0) @{ python = ($py -join ' '); esptool = $v.text.Trim(); pip = $r.text }
}

function Cmd-Port {
  $p = Get-LabPort
  return Save-Result 'port' ([bool]$p) @{ port = $p }
}

function Cmd-Flash {
  $p = Get-LabPort
  if (-not $p) { return Save-Result 'flash' $false @{ error = 'No CP2102 port (VID 10C4 PID EA60) found' } }
  if ($Image -eq 'factory') { $addr = '0x0'; $bin = Join-Path $Lab 'xrp-ticker-factory.bin' }
  else { $addr = '0x10000'; $bin = Join-Path $Lab 'xrp-ticker-app.bin' }
  if ($File) { $bin = $File }
  if (-not (Test-Path $bin)) { return Save-Result 'flash' $false @{ error = "Image not found: $bin" } }
  $r = Invoke-Py @('-m', 'esptool', '--chip', 'esp32s3', '--port', $p, '--baud', '921600', '--after', 'hard-reset', 'write-flash', $addr, $bin)
  if ($r.code -ne 0) { return Save-Result 'flash' $false @{ port = $p; image = $Image; esptool = $r.text } }
  $b = Labser @($p, 'reset', '--wait', '10')
  return Save-Result 'flash' ([bool]$b.ok) @{ port = $p; image = $Image; file = $bin; boot = $b.boot; boot_lines = $b.lines; esptool_tail = ($r.text -split "`n" | Select-Object -Last 6) -join "`n" }
}

function Get-WifiSsid {
  $lines = netsh wlan show interfaces
  foreach ($l in $lines) { if ($l -match '^\s*SSID\s*:\s*(.+)$') { return $Matches[1].Trim() } }
  return $null
}

function Get-WifiKeyPlain([string]$Ssid) {
  $lines = netsh wlan show profile name="$Ssid" key=clear
  foreach ($l in $lines) { if ($l -match '^\s*Key Content\s*:\s*(.+)$') { return $Matches[1].Trim() } }
  return $null
}

function Get-WifiCreds {
  # Returns @{ssid; key(SecureString)} or $null. Never prints the key.
  $ssid = Get-WifiSsid
  if (-not $ssid) { return $null }
  $cache = Join-Path $Secrets 'wifi.xml'
  if (Test-Path $cache) {
    $c = Import-Clixml $cache
    if ($c.ssid -eq $ssid) { return @{ ssid = $ssid; key = $c.key; source = 'cache' } }
  }
  $plain = Get-WifiKeyPlain $ssid
  if ($plain) {
    $sec = ConvertTo-SecureString $plain -AsPlainText -Force
    $plain = $null
    [pscustomobject]@{ ssid = $ssid; key = $sec } | Export-Clixml $cache
    return @{ ssid = $ssid; key = $sec; source = 'netsh' }
  }
  # Elevated helper, once: reads the key and saves it DPAPI-encrypted for this user.
  $helper = Join-Path $Secrets 'read-key.ps1'
  @'
param([string]$Ssid, [string]$Dest)
$k = $null
foreach ($l in (netsh wlan show profile name="$Ssid" key=clear)) { if ($l -match '^\s*Key Content\s*:\s*(.+)$') { $k = $Matches[1].Trim() } }
if ($k) { [pscustomobject]@{ ssid = $Ssid; key = (ConvertTo-SecureString $k -AsPlainText -Force) } | Export-Clixml $Dest }
'@ | Set-Content -Encoding UTF8 $helper
  $argList = "-NoProfile -ExecutionPolicy Bypass -File `"$helper`" -Ssid `"$ssid`" -Dest `"$cache`""
  try { Start-Process powershell -Verb RunAs -Wait -WindowStyle Hidden -ArgumentList $argList } catch { return $null }
  Remove-Item $helper -Force -ErrorAction SilentlyContinue
  if (Test-Path $cache) {
    $c = Import-Clixml $cache
    if ($c.ssid -eq $ssid) { return @{ ssid = $ssid; key = $c.key; source = 'elevated' } }
  }
  return $null
}

function Unprotect([System.Security.SecureString]$s) {
  $b = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($s)
  try { return [Runtime.InteropServices.Marshal]::PtrToStringBSTR($b) } finally { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($b) }
}

function Cmd-Wifi {
  $c = Get-WifiCreds
  if (-not $c) { return Save-Result 'wifi' $false @{ error = 'No connected Wi-Fi or key unavailable'; ssid = (Get-WifiSsid) } }
  $len = (Unprotect $c.key).Length
  return Save-Result 'wifi' $true @{ ssid = $c.ssid; key_saved = $true; key_length = $len; source = $c.source }
}

function Test-XrplWs([string]$Url) {
  try {
    $ws = New-Object System.Net.WebSockets.ClientWebSocket
    $cts = New-Object System.Threading.CancellationTokenSource 4000
    $ws.ConnectAsync([Uri]$Url, $cts.Token).Wait()
    $msg = [Text.Encoding]::UTF8.GetBytes('{"id":1,"command":"server_info"}')
    $ws.SendAsync((New-Object ArraySegment[byte] -ArgumentList @(, $msg)), 'Text', $true, $cts.Token).Wait()
    $buf = New-Object byte[] 65536
    $seg = New-Object ArraySegment[byte] -ArgumentList @(, $buf)
    $r = $ws.ReceiveAsync($seg, $cts.Token).Result
    $txt = [Text.Encoding]::UTF8.GetString($buf, 0, $r.Count)
    $ws.Dispose()
    return ($txt -match 'server_state')
  } catch { return $false }
}

function Cmd-Findnode {
  $cands = New-Object System.Collections.Generic.List[string]
  foreach ($n in 'jn-XRPL-node', 'jn-XRPL-node.local') {
    try { Resolve-DnsName $n -Type A -ErrorAction Stop | Where-Object { $_.IPAddress } | ForEach-Object { $cands.Add($_.IPAddress) } } catch {}
  }
  foreach ($ip in $cands) { if (Test-XrplWs "ws://${ip}:6006/") { return Save-Result 'findnode' $true @{ ip = $ip; how = 'name' } } }
  $hosts = New-Object System.Collections.Generic.List[string]
  $mine = Get-NetIPAddress -AddressFamily IPv4 -ErrorAction SilentlyContinue | Where-Object { $_.IPAddress -match '^(10|172|192)\.' -and $_.PrefixOrigin -ne 'WellKnown' }
  foreach ($m in $mine) { $p = $m.IPAddress.Split('.'); 1..254 | ForEach-Object { $hosts.Add("$($p[0]).$($p[1]).$($p[2]).$_") } }
  foreach ($c in 40..43) { 1..254 | ForEach-Object { $hosts.Add("192.168.$c.$_") } }
  $hosts = $hosts | Select-Object -Unique
  $open = New-Object System.Collections.Generic.List[string]
  for ($i = 0; $i -lt $hosts.Count; $i += 128) {
    $batch = $hosts[$i..([Math]::Min($i + 127, $hosts.Count - 1))]
    $tasks = @()
    foreach ($h in $batch) { $tc = New-Object System.Net.Sockets.TcpClient; $tasks += @{ h = $h; c = $tc; t = $tc.ConnectAsync($h, 6006) } }
    Start-Sleep -Milliseconds 400
    foreach ($t in $tasks) { if ($t.t.Status -eq 'RanToCompletion' -and $t.c.Connected) { $open.Add($t.h) }; $t.c.Dispose() }
  }
  foreach ($ip in $open) { if (Test-XrplWs "ws://${ip}:6006/") { return Save-Result 'findnode' $true @{ ip = $ip; how = 'scan'; open_6006 = @($open) } } }
  return Save-Result 'findnode' $false @{ error = 'No XRPL node with ws on 6006 found'; open_6006 = @($open); scanned = $hosts.Count }
}

function Cmd-Provision {
  $p = Get-LabPort
  if (-not $p) { return Save-Result 'provision' $false @{ error = 'No port' } }
  $fn = Read-Result 'findnode'
  if (-not $fn -or -not $fn.ok -or $fn.run_id -ne $RunId) { [void](Cmd-Findnode); $fn = Read-Result 'findnode' }
  $c = Get-WifiCreds
  if (-not $c) { return Save-Result 'provision' $false @{ error = 'Wi-Fi credentials unavailable' } }
  $cfg = Get-Content -Raw (Join-Path $Lab 'lab.json') | ConvertFrom-Json
  $cfg.PSObject.Properties.Remove('lab')
  $nodes = @()
  foreach ($n in $cfg.nodes) {
    if ($n.url -match '<LAN IP>') { if ($fn -and $fn.ok) { $n.url = $n.url -replace '<LAN IP>', $fn.ip } else { continue } }
    $nodes += $n
  }
  $cfg.nodes = $nodes
  $cfg | Add-Member -NotePropertyName wifi -NotePropertyValue ([pscustomobject]@{ ssid = $c.ssid; pass = (Unprotect $c.key) }) -Force
  $json = $cfg | ConvertTo-Json -Depth 8 -Compress
  $cfg = $null
  $r = Labser @($p, 'set', '--timeout', '40', '--after', "$ProvisionAfter") $json
  $json = $null
  return Save-Result 'provision' ([bool]$r.ok) @{ port = $p; ip = $r.ip; reply = $r.reply; lines = $r.lines; nodes = @($nodes | ForEach-Object { $_.url }); ssid = $c.ssid }
}

function Cmd-Serial([string]$Name, [string]$Line) {
  $p = Get-LabPort
  if (-not $p) { return Save-Result $Name $false @{ error = 'No port' } }
  $r = Labser @($p, 'cmd', $Line, '--timeout', '8')
  $d = @{ reply = $r.reply; lines = $r.lines }
  if ($r.json) { if ($Name -eq 'state') { $d.state = $r.json } else { $d.json = $r.json } }
  return Save-Result $Name ([bool]$r.ok) $d
}

function Cmd-Frame {
  $p = Get-LabPort
  if (-not $p) { return Save-Result 'frame' $false @{ error = 'No port' } }
  $st = Labser @($p, 'cmd', 'XRPT STATE', '--timeout', '8')
  $inv = $false
  if ($st.json -and $st.json.display -and $st.json.display.inverted) { $inv = $true }
  $png = Join-Path $Out 'frame.png'
  $a = @($p, 'frame', $png)
  if ($inv) { $a += '--inverted' }
  $r = Labser $a
  return Save-Result 'frame' ([bool]$r.ok) @{ png = $png; lit_pixels = $r.lit_pixels; inverted = $inv; view = $(if ($st.json) { $st.json.display.view } else { $null }); label = $(if ($st.json -and $st.json.pair) { $st.json.pair.label } else { $null }) }
}

function Invoke-Http([string]$M, [string]$P, [byte[]]$Data, [string]$ContentType, [string]$Pass) {
  $ip = Get-DeviceIp
  if (-not $ip) { throw 'Device IP unknown; run provision or state first' }
  $req = [System.Net.HttpWebRequest]::Create("http://$ip$P")
  $req.Method = $M
  $req.Timeout = 60000
  $req.ReadWriteTimeout = 120000
  if ($Pass) { $req.Headers['Authorization'] = 'Basic ' + [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes("admin:$Pass")) }
  if ($Data) {
    $req.ContentType = $ContentType
    $req.ContentLength = $Data.Length
    $s = $req.GetRequestStream(); $s.Write($Data, 0, $Data.Length); $s.Close()
  }
  try { $resp = $req.GetResponse() } catch [System.Net.WebException] { $resp = $_.Exception.Response; if (-not $resp) { throw } }
  $sr = New-Object IO.StreamReader($resp.GetResponseStream())
  $body = $sr.ReadToEnd(); $sr.Close()
  $hdr = @{}
  foreach ($k in $resp.Headers.AllKeys) { $hdr[$k] = $resp.Headers[$k] }
  $status = [int]$resp.StatusCode
  $resp.Close()
  $json = $null
  try { $json = $body | ConvertFrom-Json } catch {}
  return @{ ip = $ip; status = $status; headers = $hdr; www_authenticate = $hdr.ContainsKey('WWW-Authenticate'); body = $(if ($body.Length -gt 20000) { $body.Substring(0, 20000) } else { $body }); json = $json }
}

function Cmd-Http {
  $data = $null
  if ($Body) {
    if (Test-Path $Body) { $data = [IO.File]::ReadAllBytes((Resolve-Path $Body)) } else { $data = [Text.Encoding]::UTF8.GetBytes($Body) }
  } elseif ($Method -eq 'POST') { $data = [byte[]]@() }
  $r = Invoke-Http $Method $Path $data 'application/json' $Auth
  $ok = $r.status -ge 200 -and $r.status -lt 300
  return Save-Result 'http' $ok (@{ method = $Method; path = $Path } + $r)
}

function Cmd-Upload {
  if (-not (Test-Path $File)) { return Save-Result 'upload' $false @{ error = "File not found: $File" } }
  $bytes = [IO.File]::ReadAllBytes((Resolve-Path $File))
  $b = '----xrpt' + [Guid]::NewGuid().ToString('N')
  $head = [Text.Encoding]::ASCII.GetBytes("--$b`r`nContent-Disposition: form-data; name=`"firmware`"; filename=`"$([IO.Path]::GetFileName($File))`"`r`nContent-Type: application/octet-stream`r`n`r`n")
  $tail = [Text.Encoding]::ASCII.GetBytes("`r`n--$b--`r`n")
  $ms = New-Object IO.MemoryStream
  $ms.Write($head, 0, $head.Length); $ms.Write($bytes, 0, $bytes.Length); $ms.Write($tail, 0, $tail.Length)
  $r = Invoke-Http 'POST' '/update' $ms.ToArray() "multipart/form-data; boundary=$b" $Auth
  $ok = $r.status -ge 200 -and $r.status -lt 300
  return Save-Result 'upload' $ok (@{ file = $File; bytes = $bytes.Length } + $r)
}

function Cmd-Job {
  $data = $null
  if ($Body) { if (Test-Path $Body) { $data = [IO.File]::ReadAllBytes((Resolve-Path $Body)) } else { $data = [Text.Encoding]::UTF8.GetBytes($Body) } } else { $data = [byte[]]@() }
  $r = Invoke-Http 'POST' $Path $data 'application/json' $Auth
  if ($r.status -ne 202 -or -not $r.json) { return Save-Result 'job' $false (@{ path = $Path; stage = 'start' } + $r) }
  $id = $r.json.job
  $end = (Get-Date).AddSeconds(30)
  while ((Get-Date) -lt $end) {
    Start-Sleep -Milliseconds 700
    $g = Invoke-Http 'GET' "/api/job?id=$id" $null $null $Auth
    if ($g.json -and $g.json.done) { return Save-Result 'job' $true @{ path = $Path; job = $id; result = $g.json.result } }
  }
  return Save-Result 'job' $false @{ path = $Path; job = $id; error = 'Timed out after 30 s' }
}

function Cmd-Aps {
  $list = @()
  foreach ($l in (netsh wlan show networks mode=bssid)) { if ($l -match '^SSID \d+ : (.*)$') { $list += $Matches[1].Trim() } }
  return Save-Result 'aps' ($list.Count -gt 0) @{ ssids = $list }
}

function Cmd-Monitor {
  $p = Get-LabPort
  if (-not $p) { return Save-Result 'monitor' $false @{ error = 'No port' } }
  $log = Join-Path $Out 'monitor.log'
  $a = @($p, 'monitor', "$Seconds", $log)
  if ($Reset) { $a += '--reset' }
  $r = Labser $a
  $tail = @()
  if (Test-Path $log) { $tail = Get-Content $log | Where-Object { $_ -notmatch '^XRPT OK [0-9a-f]{2048}$' } | Select-Object -Last 120 }
  return Save-Result 'monitor' ([bool]$r.ok) @{ file = $log; lines = $r.lines; tail = $tail }
}

function Cmd-All {
  $steps = [ordered]@{}
  $steps.port = Cmd-Port
  if ($steps.port) { $steps.flash = Cmd-Flash }
  $steps.wifi = Cmd-Wifi
  $steps.findnode = Cmd-Findnode
  if ($steps.flash -and $steps.wifi) { $steps.provision = Cmd-Provision }
  if ($steps.provision) {
    $deadline = (Get-Date).AddSeconds(60)
    do { Start-Sleep -Seconds 3; $steps.state = Cmd-Serial 'state' 'XRPT STATE'; $s = (Read-Result 'state').state }
    while ((Get-Date) -lt $deadline -and -not ($s -and $s.node -and $s.node.connected -and $s.pair -and $s.pair.mid -gt 0))
    $steps.frame = Cmd-Frame
    $script:Method = 'GET'; $script:Path = '/api/state'
    try { $steps.http = Cmd-Http } catch { $steps.http = $false }
  }
  $ok = -not ($steps.Values -contains $false) -and $steps.Contains('http')
  $summary = [ordered]@{}
  foreach ($k in $steps.Keys) { $summary[$k] = $steps[$k] }
  $fl = Read-Result 'flash'; $pr = Read-Result 'provision'; $st = Read-Result 'state'; $ht = Read-Result 'http'
  return Save-Result 'summary' $ok @{ steps = $summary; boot = $(if ($fl) { $fl.boot }); ip = $(if ($pr) { $pr.ip }); state = $(if ($st) { $st.state }); http_status = $(if ($ht) { $ht.status }) }
}

try {
  switch ($Command) {
    'setup' { $ok = Cmd-Setup }
    'port' { $ok = Cmd-Port }
    'flash' { $ok = Cmd-Flash }
    'wifi' { $ok = Cmd-Wifi }
    'findnode' { $ok = Cmd-Findnode }
    'provision' { $ok = Cmd-Provision }
    'ping' { $ok = Cmd-Serial 'ping' 'XRPT PING' }
    'get' { $ok = Cmd-Serial 'get' 'XRPT GET' }
    'state' { $ok = Cmd-Serial 'state' 'XRPT STATE' }
    'serial' { $ok = Cmd-Serial 'serial' $Text }
    'frame' { $ok = Cmd-Frame }
    'http' { $ok = Cmd-Http }
    'upload' { $ok = Cmd-Upload }
    'job' { $ok = Cmd-Job }
    'aps' { $ok = Cmd-Aps }
    'monitor' { $ok = Cmd-Monitor }
    'all' { [void](Cmd-Setup); $ok = Cmd-All }
    default { $ok = Save-Result 'error' $false @{ error = "Unknown command $Command" } }
  }
} catch {
  $ok = Save-Result $Command $false @{ error = $_.Exception.Message; at = $_.InvocationInfo.PositionMessage }
}
Write-Host "lab.ps1 $Command run_id=$RunId ok=$ok -> $Out\$Command.json"
if ($ok) { exit 0 } else { exit 1 }
