param(
    [Parameter(Mandatory = $true)][string] $VmDlls,
    [Parameter(Mandatory = $true)][string] $Output
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'pe.ps1')

function Get-Exports($Pe, [string] $ExpectedName) {
    $directory = Get-PeDirectory $Pe 0
    if ($directory.Size -lt 40 -or ($Pe.Characteristics -band 0x2000) -eq 0) {
        throw "Expected a DLL with an export table in $($Pe.Path)."
    }
    $offset = Resolve-PeRva $Pe $directory.Address 40
    $imageName = Read-PeString $Pe ([BitConverter]::ToUInt32($Pe.Bytes, $offset + 12))
    if ($imageName -ine $ExpectedName) {
        throw "Expected export module $ExpectedName, found $imageName."
    }
    $ordinalBase = [BitConverter]::ToUInt32($Pe.Bytes, $offset + 16)
    $functionCount = [BitConverter]::ToUInt32($Pe.Bytes, $offset + 20)
    $nameCount = [BitConverter]::ToUInt32($Pe.Bytes, $offset + 24)
    $functions = Resolve-PeRva $Pe ([BitConverter]::ToUInt32($Pe.Bytes, $offset + 28)) (4L * $functionCount)
    $exports = @{}
    for ($i = 0; $i -lt $functionCount; $i++) {
        $address = [BitConverter]::ToUInt32($Pe.Bytes, $functions + 4 * $i)
        if ($address -eq 0) { continue }
        $forwarder = $null
        if ($address -ge $directory.Address -and $address -lt ([long] $directory.Address + $directory.Size)) {
            $forwarder = Read-PeString $Pe $address
        }
        $exports[$i] = [ordered]@{
            Ordinal = $ordinalBase + $i
            Names = [Collections.Generic.List[string]]::new()
            Forwarder = $forwarder
        }
    }
    if ($nameCount) {
        $names = Resolve-PeRva $Pe ([BitConverter]::ToUInt32($Pe.Bytes, $offset + 32)) (4L * $nameCount)
        $ordinals = Resolve-PeRva $Pe ([BitConverter]::ToUInt32($Pe.Bytes, $offset + 36)) (2L * $nameCount)
        for ($i = 0; $i -lt $nameCount; $i++) {
            $index = [int] [BitConverter]::ToUInt16($Pe.Bytes, $ordinals + 2 * $i)
            if (!$exports.ContainsKey($index)) { throw "Export name points to a missing address." }
            $name = Read-PeString $Pe ([BitConverter]::ToUInt32($Pe.Bytes, $names + 4 * $i))
            $exports[$index].Names.Add($name)
        }
    }
    foreach ($index in ($exports.Keys | Sort-Object)) {
        $exports[$index]
    }
}

$version = (Get-Content -LiteralPath (Join-Path $VmDlls 'version.txt') -Raw).Trim()
if ($version -notmatch '\b5\.0+\.2195\b') {
    throw "Expected a Windows 2000 build 2195 version record, found '$version'."
}

$modules = @(foreach ($dll in (Get-ChildItem -LiteralPath $VmDlls -Filter '*.dll' -File | Sort-Object Name)) {
    $name = $dll.Name.ToLowerInvariant()
    $pe = Read-Pe32 $dll.FullName
    [ordered]@{
        Name = $name
        Version = $dll.VersionInfo.FileVersion
        SHA256 = Get-Sha256 $dll.FullName
        Exports = @(Get-Exports $pe $name)
    }
})
foreach ($name in 'kernel32.dll', 'user32.dll', 'gdi32.dll', 'comctl32.dll', 'msvcrt.dll', 'ntdll.dll') {
    if ($name -notin $modules.Name) { throw "The VM inventory is missing $name." }
}

$inventory = [ordered]@{
    Format = 1
    OsVersion = $version
    Modules = $modules
}
$moduleJson = $inventory.Modules | ForEach-Object { $_ | ConvertTo-Json -Depth 8 -Compress }
$moduleList = $moduleJson -join (',' + [Environment]::NewLine)
$osJson = ConvertTo-Json -InputObject $inventory.OsVersion -Compress
@(
    "{`"Format`":$($inventory.Format),`"OsVersion`":$osJson,`"Modules`":["
    $moduleList
    ']}'
) | Set-Content -LiteralPath $Output -Encoding UTF8
Write-Host "Wrote export inventories for $($modules.Count) Windows 2000 DLLs to $Output."
