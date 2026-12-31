#requires -Version 7.2
<#
.SYNOPSIS
Plan a lamp command, inspect an offline rollback package, or explicitly contact a lamp.
.DESCRIPTION
No network access without -Run. The rollback check only reads the sealed files.
It verifies the application image, not EEPROM, filesystem or a full flash dump.
The recovery directory and optional token use Windows CurrentUser DPAPI.
A token file contains the protected UTF-8 bytes of one bearer token and can
only be sent to rayanlamp.local on the default port. Use a trusted local LAN.
.EXAMPLE
./tools/lamp.ps1 -Action CheckRestore -RecoveryDirectory ./recovery
.EXAMPLE
./tools/lamp.ps1 -Action Status -Run -Json
.EXAMPLE
./tools/lamp.ps1 -Action Buzzer -Enabled 1 -TokenFile ./admin.dpapi -Run
#>
[CmdletBinding()]
param(
    [ValidateSet('Plan','Status','CheckRestore','On','Off','Toggle','Buzzer','Lamps')]
    [string]$Action = 'Plan',
    [string]$HostName = 'rayanlamp.local',
    [ValidateRange(1,65535)][int]$Port = 80,
    [string]$RecoveryDirectory = '.',
    [string]$TokenFile,
    [ValidateSet('0','1')][string]$Enabled,
    [ValidateRange(1,60)][int]$TimeoutSeconds = 6,
    [switch]$Run,
    [switch]$Json
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$clock = [Diagnostics.Stopwatch]::StartNew()
$failure = 'Request could not be completed safely.'
$attempted = $false
$utf8 = [Text.UTF8Encoding]::new($false,$true)
$routes = @{
    Status = '/lamp/get'; On = '/lamp/on'; Off = '/lamp/off'
    Toggle = '/lamp/toggle'; Buzzer = '/api/buzzer'; Lamps = '/api/lamps'
}

function Stop-Lamp([string]$Message) {
    $script:failure = $Message
    throw 'Lamp operation stopped.'
}

function Read-LampProtected([string]$File, [int]$Limit) {
    if (!$IsWindows) { Stop-Lamp 'These DPAPI files require the original Windows user account.' }
    $path = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($File)
    if ($path -notmatch '^[A-Za-z]:[\\/]' -or [IO.DriveInfo]::new([IO.Path]::GetPathRoot($path)).DriveType -eq 'Network') {
        Stop-Lamp 'Use a local recovery or token file.'
    }
    $stream = [IO.File]::OpenRead($path)
    try {
        if ($stream.Length -lt 1 -or $stream.Length -gt ($Limit + 4096)) {
            Stop-Lamp 'Protected file is empty or too large.'
        }
        $bytes = [byte[]]::new($stream.Length)
        $at = 0
        while ($at -lt $bytes.Length) {
            $count = $stream.Read($bytes,$at,$bytes.Length - $at)
            if (!$count) { Stop-Lamp 'Protected file was truncated.' }
            $at += $count
        }
    } finally { $stream.Dispose() }
    $plain = [Security.Cryptography.ProtectedData]::Unprotect($bytes,$null,'CurrentUser')
    if (!$plain.Length -or $plain.Length -gt $Limit) {
        [Array]::Clear($plain)
        Stop-Lamp 'Decrypted file is empty or too large.'
    }
    return ,$plain
}

function Test-LampRestore {
    $config = $reference = $image = $body = $buffer = $null
    try {
        $script:failure = 'Unable to open sealed recovery metadata. Check the directory and Windows account.'
        $config = Read-LampProtected (Join-Path $RecoveryDirectory 'RayanLamp.config.json.dpapi') 524288
        $settings = $utf8.GetString($config) | ConvertFrom-Json -AsHashtable -Depth 12
        $info = $settings['update/info'] | ConvertFrom-Json -AsHashtable -Depth 6
        if ($settings.Host -ne $HostName -or $info.product -ne 'rayanlamp') {
            Stop-Lamp 'Recovery metadata belongs to a different host or product.'
        }
        $script:failure = 'Unable to read the sealed SHA-256 reference.'
        $reference = Read-LampProtected (Join-Path $RecoveryDirectory 'RayanLamp.sha256.dpapi') 64
        $expected = $utf8.GetString($reference)
        if ($expected -notmatch '^[A-Fa-f0-9]{64}$') { Stop-Lamp 'Invalid SHA-256 reference.' }

        $script:failure = 'Unable to open the sealed application sketch.'
        $image = Read-LampProtected (Join-Path $RecoveryDirectory 'RayanLamp.sketch.dpapi') 4194304
        if ($image.Length -lt 24 -or $image[0] -notin 0xE9,0xEA -or $image.Length -ne $info.size) {
            Stop-Lamp 'Application header or length differs from the recorded ESP sketch.'
        }
        if ([Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($image)) -ne $expected) {
            Stop-Lamp 'Application SHA-256 differs from the sealed reference.'
        }
        if ([Convert]::ToHexString([Security.Cryptography.MD5]::HashData($image)) -ne $info.hash) {
            Stop-Lamp 'Application MD5 differs from the recorded device metadata.'
        }

        $script:failure = 'Unable to read the sealed gzip restore body.'
        $body = Read-LampProtected (Join-Path $RecoveryDirectory 'RayanLamp.restore.bin.dpapi') 4259840
        if ($body.Length -lt 18 -or [BitConverter]::ToUInt32($body,$body.Length - 4) -ne $image.Length) {
            Stop-Lamp 'Restore archive is truncated or reports a different image size.'
        }
        $script:failure = 'Restore archive failed gzip integrity checks.'
        $stream = [IO.MemoryStream]::new($body,$false)
        $zip = [IO.Compression.GZipStream]::new($stream,[IO.Compression.CompressionMode]::Decompress)
        try {
            # Never inflate more than the independently checked sketch plus one byte.
            $buffer = [byte[]]::new($image.Length)
            $at = 0
            while ($at -lt $buffer.Length) {
                $count = $zip.Read($buffer,$at,$buffer.Length - $at)
                if (!$count) { break }
                $at += $count
            }
            if ($at -ne $image.Length -or $zip.ReadByte() -ne -1 -or
                ![Linq.Enumerable]::SequenceEqual[byte]($image,$buffer)) {
                Stop-Lamp 'Restore body does not reproduce the sealed sketch.'
            }
        } finally { $zip.Dispose(); $stream.Dispose() }
        return [ordered]@{
            scope = 'application'; device_metadata = 'matched'; sha256 = 'matched'
            gzip = 'matched'; full_flash = $false; restore_executed = $false
        }
    } finally {
        foreach ($item in @($config,$reference,$image,$body,$buffer)) {
            if ($null -ne $item) { [Array]::Clear($item) }
        }
    }
}

function Invoke-LampRequest([string]$Verb, [uri]$Uri) {
    $script:failure = 'Unable to prepare the request.'
    $handler = [Net.Http.SocketsHttpHandler]::new()
    $handler.AllowAutoRedirect = $false
    $handler.UseProxy = $false
    $handler.UseCookies = $false
    $client = [Net.Http.HttpClient]::new($handler)
    $client.Timeout = [TimeSpan]::FromSeconds($TimeoutSeconds)
    $client.MaxResponseContentBufferSize = 32768
    $req = [Net.Http.HttpRequestMessage]::new([Net.Http.HttpMethod]::new($Verb),$Uri)
    $resp = $key = $reply = $null
    try {
        $req.Headers.ConnectionClose = $true
        if ($TokenFile) {
            $script:failure = 'Cannot open the sealed token. Verify its Windows account and encoding.'
            $key = Read-LampProtected $TokenFile 1024
            $token = $utf8.GetString($key)
            if ($token -cnotmatch '\A[A-Za-z0-9._~+/-]+=*\z') { Stop-Lamp 'Invalid bearer token format.' }
            $req.Headers.Authorization = [Net.Http.Headers.AuthenticationHeaderValue]::new('Bearer',$token)
        }
        if ($Action -eq 'Buzzer') {
            $fields = [Collections.Generic.Dictionary[string,string]]::new()
            $fields.Add('enabled',$Enabled)
            $req.Content = [Net.Http.FormUrlEncodedContent]::new($fields)
        } else {
            # Null content allows the HTTP handler to replay even a POST after
            # an early disconnect. Send a real zero-length body exactly once.
            $req.Content = [Net.Http.ByteArrayContent]::new([byte[]]::new(0))
        }
        $script:failure = 'No verified response. Check the connection and inspect lamp status before retrying.'
        $script:attempted = $true
        $resp = $client.Send($req)
        if ($resp.StatusCode -ne [Net.HttpStatusCode]::OK) {
            Stop-Lamp "Lamp returned HTTP $([int]$resp.StatusCode). No redirect or retry."
        }
        $script:failure = 'Unexpected device reply. Inspect status before retrying.'
        $reply = $resp.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult()
        $text = $utf8.GetString($reply).Trim()
        if ($Action -eq 'Status') {
            if ($text -cnotin @('ON','OFF')) { Stop-Lamp $script:failure }
            return [ordered]@{ state = $text }
        }
        if ($Action -in 'Buzzer','Lamps') {
            $doc = $text | ConvertFrom-Json -AsHashtable -Depth 8
            if ($doc -isnot [Collections.IDictionary]) { Stop-Lamp $script:failure }
            if ($Action -eq 'Buzzer') {
                if ($doc['enabled'] -isnot [bool] -or $doc['enabled'] -ne ($Enabled -eq '1')) {
                    Stop-Lamp 'Buzzer response did not confirm the requested setting.'
                }
                return [ordered]@{ confirmed = $true }
            }
            if ($doc['mode'] -cnotin @('lampcontroller','rayanlamp') -or
                $doc['lamps'] -isnot [array] -or $doc['buzzer'] -isnot [bool]) {
                Stop-Lamp $script:failure
            }
            return [ordered]@{ lamp_count = $doc['lamps'].Length }
        }
        if ($text -cne 'ok!') { Stop-Lamp $script:failure }
        return [ordered]@{ acknowledgment = 'ok!' }
    } finally {
        if ($null -ne $key) { [Array]::Clear($key) }
        if ($null -ne $reply) { [Array]::Clear($reply) }
        if ($resp) { $resp.Dispose() }
        $req.Dispose()
        $client.Dispose()
    }
}

function Write-LampReport([Collections.IDictionary]$Record) {
    if ($Json) {
        $Record | ConvertTo-Json -Compress -Depth 5
        return
    }
    $color = ![Console]::IsOutputRedirected -and $Host.UI.SupportsVirtualTerminal -and
             $null -eq $env:NO_COLOR -and $env:TERM -ne 'dumb'
    $reset = if ($color) { "`e[0m" } else { '' }
    $accent = if ($color) { "`e[1;96m" } else { '' }
    $result = if ($color) { if ($Record.ok) { "`e[92m" } else { "`e[91m" } } else { '' }
    "${accent}RayanLamp${reset}  /  $($Record.action)"
    if (!$Record.ok) {
        "${result}Stopped${reset}    $($Record.message)"
    } elseif ($Record.action -eq 'CheckRestore') {
        "${result}Verified${reset}   Application identity, size, MD5 and SHA-256"
        'Archive    Gzip expands to the same sketch'
        'Scope      Application only. Full flash and saved settings are separate.'
    } elseif ($Record.action -eq 'Plan') {
        'Read       Status, Lamps'
        'Control    On, Off, Toggle, Buzzer -Enabled 0 or 1'
        'Recovery   CheckRestore -RecoveryDirectory <folder>'
        'Access     -TokenFile <sealed file> for authenticated calls'
        'Output     -Json for a machine-readable result'
    } else {
        "Request    $($Record.method) $($Record.path)"
        if ($Record.action -eq 'Buzzer') { "Enabled    $($Record.enabled)" }
        if ($Record.network_attempted) {
            if ($Record.action -eq 'Status') { "${result}State${reset}      $($Record.state)" }
            elseif ($Record.action -eq 'Lamps') { "${result}Lamps${reset}      $($Record.lamp_count)" }
            elseif ($Record.action -eq 'Buzzer') { "${result}Confirmed${reset}  Device reported the requested buzzer setting." }
            else { "${result}Accepted${reset}   Check Status to confirm the reported state." }
        }
    }
    if (!$Record.network_attempted) {
        if ($Record.action -eq 'CheckRestore' -or !$Record.ok) { 'Offline    No request sent' }
        else { 'Offline    Add -Run to a device command to send it once.' }
    }
    "Elapsed    $($Record.elapsed_ms) ms"
}

$record = [ordered]@{ ok = $true; action = $Action }
try {
    if ($HostName.Length -gt 253 -or $HostName -cnotmatch '\A[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?(?:\.[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?)*\z' -or
        [Uri]::CheckHostName($HostName) -ne [UriHostNameType]::Dns) {
        Stop-Lamp 'Supply a DNS hostname without a scheme, port, path or credentials.'
    }
    if ($PSBoundParameters.ContainsKey('TokenFile') -and [string]::IsNullOrWhiteSpace($TokenFile)) {
        Stop-Lamp 'Supply the path to the sealed token.'
    }
    if ($TokenFile -and ($HostName -ne 'rayanlamp.local' -or $Port -ne 80)) {
        Stop-Lamp 'Bearer credentials are restricted to the default local lamp origin.'
    }
    if ($Action -eq 'Buzzer' -and !$PSBoundParameters.ContainsKey('Enabled')) {
        Stop-Lamp 'Specify -Enabled 1 or -Enabled 0 for Buzzer.'
    }
    if ($Action -ne 'Buzzer' -and $PSBoundParameters.ContainsKey('Enabled')) {
        Stop-Lamp 'Use -Enabled only with Buzzer.'
    }
    if ($Action -eq 'CheckRestore') {
        $record += Test-LampRestore
    } elseif ($Action -ne 'Plan') {
        $record.method = if ($Action -in 'Status','Lamps') { 'GET' } else { 'POST' }
        $record.path = $routes[$Action]
        if ($Action -eq 'Buzzer') { $record.enabled = [int]$Enabled }
        if ($Run) {
            $uri = [UriBuilder]::new('http',$HostName,$Port,$record.path).Uri
            $record += Invoke-LampRequest $record.method $uri
        }
    }
} catch {
    $record.ok = $false
    $record.message = $failure
}
$record.network_attempted = $attempted
$record.elapsed_ms = $clock.ElapsedMilliseconds
Write-LampReport $record
if (!$record.ok) { exit 1 }
