param()

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$configFile = Join-Path $root 'sdkconfig'
if (-not (Test-Path $configFile)) {
    Write-Warning 'First run idf.py set-target esp32, then configure_snmp.ps1. set-target overwrites sdkconfig.'
}

$ssid = Read-Host 'Wi-Fi SSID'
$securePassword = Read-Host 'Wi-Fi password' -AsSecureString
$bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($securePassword)
try {
    $password = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr)
} finally {
    [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr)
}
$community = Read-Host 'SNMP community [public]'
if ([string]::IsNullOrEmpty($community)) { $community = 'public' }

if ([string]::IsNullOrWhiteSpace($ssid) -or [Text.Encoding]::UTF8.GetByteCount($ssid) -gt 32) {
    throw 'SSID must be nonempty and at most 32 UTF-8 bytes.'
}
if ([Text.Encoding]::UTF8.GetByteCount($password) -gt 63) {
    throw 'Wi-Fi password must be at most 63 UTF-8 bytes.'
}
if ($community.Length -gt 64 -or $community.Length -eq 0) {
    throw 'SNMP community must contain 1..64 characters.'
}

function Quote-Kconfig([string]$value) {
    return '"' + $value.Replace('\', '\\').Replace('"', '\"') + '"'
}

$config = if (Test-Path $configFile) { [IO.File]::ReadAllText($configFile) } else { '' }
$settings = [ordered]@{
    CONFIG_SNMP_MONITOR_WIFI_SSID     = $ssid
    CONFIG_SNMP_MONITOR_WIFI_PASSWORD = $password
    CONFIG_SNMP_MONITOR_COMMUNITY     = $community
}

foreach ($entry in $settings.GetEnumerator()) {
    $line = $entry.Key + '=' + (Quote-Kconfig $entry.Value)
    $pattern = '(?m)^' + [regex]::Escape($entry.Key) + '=.*$'
    if ([regex]::IsMatch($config, $pattern)) {
        $config = [regex]::Replace($config, $pattern,
            [Text.RegularExpressions.MatchEvaluator]{ param($m) $line })
    } else {
        $config = $config.TrimEnd("`r", "`n") + "`n" + $line + "`n"
    }
}

[IO.File]::WriteAllText($configFile, $config, [Text.UTF8Encoding]::new($false))
Write-Host 'Saved local Wi-Fi and SNMP settings in git-ignored sdkconfig.'
Write-Host 'Build with: idf.py reconfigure'
Write-Host '            idf.py build'
