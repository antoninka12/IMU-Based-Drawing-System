param(
    [Parameter(Mandatory = $true)][string]$Ip,
    [string]$Community = 'public'
)

$ErrorActionPreference = 'Stop'
$get = Get-Command snmpget -ErrorAction SilentlyContinue
$walk = Get-Command snmpwalk -ErrorAction SilentlyContinue
if (-not $get -or -not $walk) {
    throw 'Install Net-SNMP (snmpget and snmpwalk) separately and add it to PATH.'
}

$root = '.1.3.6.1.3.9999.1'
$names = @('deviceUptime', 'imuSampleCount', 'i2cErrorCount',
           'blePacketCount', 'bleConnected', 'imuSamplingRateHz')
for ($i = 0; $i -lt $names.Count; $i++) {
    $oid = $root + '.' + ($i + 1) + '.0'
    Write-Host ($names[$i] + '  ' + $oid)
    & $get.Source -v 2c -c $Community -On $Ip $oid
    if ($LASTEXITCODE -ne 0) { throw "snmpget failed for $oid" }
}
Write-Host 'Full diagnostic tree:'
& $walk.Source -v 2c -c $Community -On $Ip $root
if ($LASTEXITCODE -ne 0) { throw 'snmpwalk failed' }
