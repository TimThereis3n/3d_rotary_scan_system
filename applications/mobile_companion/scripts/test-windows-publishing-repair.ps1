# Offline checks: these functions replace all firewall commands in this process.
$ErrorActionPreference='Stop'
$global:ScanFirewallRepairTestState=@{}
$root=Join-Path ([IO.Path]::GetTempPath()) ('scan-firewall-test-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root | Out-Null
$fakePython=Join-Path $root 'python.exe'
[IO.File]::WriteAllText($fakePython,'fixture only')
$repair=Join-Path $PSScriptRoot 'repair-windows-publishing.ps1'
function Assert($condition,$message){if(!$condition){throw $message}}
function Reset-Fixture {
    $global:ScanFirewallRepairTestState.rule=[pscustomobject]@{Name='ScanCompanion-Fixture';Direction='Inbound';Action='Allow';Enabled='True';Profile='Public'}
    $global:ScanFirewallRepairTestState.app=[pscustomobject]@{Program=$fakePython}
    $global:ScanFirewallRepairTestState.port=[pscustomobject]@{Protocol='TCP';LocalPort='8443'}
    $global:ScanFirewallRepairTestState.scope=[pscustomobject]@{LocalAddress=@('192.0.2.10');RemoteAddress=@('192.0.2.0/24')}
    $global:ScanFirewallRepairTestState.adapter=[pscustomobject]@{InterfaceAlias=@('Fixture WLAN')}
    $global:ScanFirewallRepairTestState.sets=0;$global:ScanFirewallRepairTestState.corruptAfterSet=$false
}
function Get-NetFirewallRule {param($PolicyStore,$Name) return $global:ScanFirewallRepairTestState.rule}
function Get-NetFirewallApplicationFilter {param([Parameter(ValueFromPipeline=$true)]$InputObject) process {
    if($global:ScanFirewallRepairTestState.corruptAfterSet -and $global:ScanFirewallRepairTestState.sets -eq 1){return [pscustomobject]@{Program='mismatch'}}
    return $global:ScanFirewallRepairTestState.app
}}
function Get-NetFirewallPortFilter {param([Parameter(ValueFromPipeline=$true)]$InputObject) process{return $global:ScanFirewallRepairTestState.port}}
function Get-NetFirewallAddressFilter {param([Parameter(ValueFromPipeline=$true)]$InputObject) process{return $global:ScanFirewallRepairTestState.scope}}
function Get-NetFirewallInterfaceFilter {param([Parameter(ValueFromPipeline=$true)]$InputObject) process{return $global:ScanFirewallRepairTestState.adapter}}
function Set-NetFirewallAddressFilter {
    param([Parameter(ValueFromPipeline=$true)]$InputObject,$LocalAddress,$RemoteAddress)
    process {$global:ScanFirewallRepairTestState.sets++;$global:ScanFirewallRepairTestState.scope=[pscustomobject]@{LocalAddress=@($LocalAddress);RemoteAddress=@($RemoteAddress)}}
}
try {
    Reset-Fixture
    $backup=Join-Path $root 'before.json'
    & $repair -RuleName $global:ScanFirewallRepairTestState.rule.Name -BackupPath $backup -WhatIf
    Assert ($global:ScanFirewallRepairTestState.sets -eq 0 -and !(Test-Path -LiteralPath $backup)) 'WhatIf must not change or back up firewall state'
    & $repair -RuleName $global:ScanFirewallRepairTestState.rule.Name -BackupPath $backup
    Assert ($global:ScanFirewallRepairTestState.sets -eq 1 -and [string]$global:ScanFirewallRepairTestState.scope.LocalAddress -eq 'Any' -and [string]$global:ScanFirewallRepairTestState.scope.RemoteAddress -eq 'LocalSubnet') 'DHCP-safe scope not applied'
    $saved=Get-Content -LiteralPath $backup -Raw | ConvertFrom-Json
    Assert ([string]$saved.LocalAddress -eq '192.0.2.10' -and $saved.Program -eq $fakePython -and $saved.LocalPort -eq '8443') 'Original scope must be backed up'
    & $repair -RuleName $global:ScanFirewallRepairTestState.rule.Name -BackupPath $backup
    Assert ($global:ScanFirewallRepairTestState.sets -eq 1) 'Already repaired rule must be idempotent'
    foreach($bad in @('name','adapter','program','remote','port')) {
        Reset-Fixture
        switch($bad){'name'{$global:ScanFirewallRepairTestState.rule.Name='Unrelated'} 'adapter'{$global:ScanFirewallRepairTestState.adapter.InterfaceAlias=@('Any')} 'program'{$global:ScanFirewallRepairTestState.app.Program='Any'} 'remote'{$global:ScanFirewallRepairTestState.scope.RemoteAddress=@('Any')} 'port'{$global:ScanFirewallRepairTestState.port.LocalPort='Any'}}
        $rejected=$false
        try{& $repair -RuleName $global:ScanFirewallRepairTestState.rule.Name -BackupPath (Join-Path $root "$bad.json")}catch{$rejected=$true}
        Assert ($rejected -and $global:ScanFirewallRepairTestState.sets -eq 0) "Unsafe $bad rule must be rejected before mutation"
    }
    Reset-Fixture;$global:ScanFirewallRepairTestState.corruptAfterSet=$true;$rejected=$false
    try{& $repair -RuleName $global:ScanFirewallRepairTestState.rule.Name -BackupPath (Join-Path $root 'rollback.json')}catch{$rejected=$true}
    Assert ($rejected -and $global:ScanFirewallRepairTestState.sets -eq 2 -and [string]$global:ScanFirewallRepairTestState.scope.LocalAddress -eq '192.0.2.10' -and [string]$global:ScanFirewallRepairTestState.scope.RemoteAddress -eq '192.0.2.0/24') 'Verification failure must restore original address scope'
    Write-Output 'Offline firewall checks passed: preview, backup/apply, idempotence, five unsafe-rule cases and rollback. No real firewall calls.'
} finally {
    Remove-Variable -Name ScanFirewallRepairTestState -Scope Global
    # Only this unique, validated temporary fixture directory is removed.
    $resolved=[IO.Path]::GetFullPath($root)
    $tempRoot=[IO.Path]::GetFullPath([IO.Path]::GetTempPath())
    if(!$resolved.StartsWith($tempRoot,[StringComparison]::OrdinalIgnoreCase) -or [IO.Path]::GetFileName($resolved) -notlike 'scan-firewall-test-*'){throw 'Unexpected fixture cleanup path'}
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
