[CmdletBinding(SupportsShouldProcess=$true)]
param(
    [Parameter(Mandatory=$true)][string]$RuleName,
    [Parameter(Mandatory=$true)][string]$BackupPath
)

# Repair only an existing, restricted Scan Companion publishing rule.
# Keep interpreter, TCP port, adapter and profile unchanged; DHCP addresses
# must not be baked into either the local address or remote subnet.
$ErrorActionPreference = 'Stop'
$rule = Get-NetFirewallRule -PolicyStore PersistentStore -Name $RuleName
$application = $rule | Get-NetFirewallApplicationFilter
$port = $rule | Get-NetFirewallPortFilter
$scope = $rule | Get-NetFirewallAddressFilter
$adapter = $rule | Get-NetFirewallInterfaceFilter
if ($rule.Name -notlike 'ScanCompanion-*' -or [string]$rule.Direction -ne 'Inbound' -or
    [string]$rule.Action -ne 'Allow' -or [string]$rule.Enabled -ne 'True' -or
    [string]$port.Protocol -notin @('TCP', '6') -or [string]$port.LocalPort -notmatch '^\d+$' -or
    [int]$port.LocalPort -lt 1024 -or [int]$port.LocalPort -gt 65535 -or
    @($adapter.InterfaceAlias).Count -ne 1 -or [string]$adapter.InterfaceAlias -in @('', 'Any') -or
    [string]$adapter.InterfaceAlias -match '[*?\[\]]' -or
    ![IO.Path]::IsPathRooted($application.Program) -or !(Test-Path -LiteralPath $application.Program -PathType Leaf) -or
    [IO.Path]::GetFileName($application.Program) -notmatch '^python(?:\d+(?:\.\d+)?)?\.exe$') {
    throw 'Rule is not a restricted existing Scan Companion Python/TCP/adapter allow rule; nothing changed.'
}
if (@($scope.RemoteAddress | Where-Object { $_ -ne 'LocalSubnet' -and $_ -notmatch '^\d{1,3}(?:\.\d{1,3}){3}/(?:\d{1,2}|\d{1,3}(?:\.\d{1,3}){3})$' }).Count) {
    throw 'Remote scope differs from the expected local subnet rule; nothing changed.'
}
$before = [ordered]@{Name=$rule.Name;Program=$application.Program;Protocol=[string]$port.Protocol;
    LocalPort=@($port.LocalPort);LocalAddress=@($scope.LocalAddress);RemoteAddress=@($scope.RemoteAddress);
    InterfaceAlias=@($adapter.InterfaceAlias);Profile=[string]$rule.Profile;Enabled=[string]$rule.Enabled;
    Direction=[string]$rule.Direction;Action=[string]$rule.Action}
if ([string]$scope.LocalAddress -eq 'Any' -and [string]$scope.RemoteAddress -eq 'LocalSubnet') {
    Write-Output 'Publishing rule already follows the current adapter subnet; no change needed.'
    return
}
if ($PSCmdlet.ShouldProcess($RuleName, 'Allow the same Python/TCP/adapter/profile from LocalSubnet with no fixed local IP')) {
    if (Test-Path -LiteralPath $BackupPath) { throw 'Backup already exists; choose a new file so the original snapshot is preserved.' }
    $before | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $BackupPath -Encoding UTF8
    try {
        $scope | Set-NetFirewallAddressFilter -LocalAddress Any -RemoteAddress LocalSubnet
        $afterRule = Get-NetFirewallRule -PolicyStore PersistentStore -Name $RuleName
        $after = $afterRule | Get-NetFirewallAddressFilter
        $afterProgram = $afterRule | Get-NetFirewallApplicationFilter
        $afterPort = $afterRule | Get-NetFirewallPortFilter
        $afterAdapter = $afterRule | Get-NetFirewallInterfaceFilter
        if ([string]$after.LocalAddress -ne 'Any' -or [string]$after.RemoteAddress -ne 'LocalSubnet' -or
            $afterProgram.Program -ne $application.Program -or [string]$afterPort.LocalPort -ne [string]$port.LocalPort -or
            [string]$afterAdapter.InterfaceAlias -ne [string]$adapter.InterfaceAlias -or [string]$afterRule.Profile -ne [string]$rule.Profile) {
            throw 'Post-update scope verification failed.'
        }
    } catch {
        $originalError = $_
        $scope | Set-NetFirewallAddressFilter -LocalAddress $before.LocalAddress -RemoteAddress $before.RemoteAddress
        throw $originalError
    }
    Write-Output 'Updated address scope only; Python, TCP port, adapter and profile preserved. LocalSubnet follows DHCP changes.'
}
