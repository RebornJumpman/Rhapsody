param(
    [Parameter(Mandatory = $true)][string] $Executable,
    [Parameter(Mandatory = $true)][string] $Objdump,
    [Parameter(Mandatory = $true)][string] $Baseline,
    [Parameter(Mandatory = $true)][string] $Report
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'pe.ps1')

function Get-PeImports($Pe) {
    $directory = Get-PeDirectory $Pe 1
    if (!$directory.Address -or $directory.Size -lt 20) { throw 'Missing import directory.' }
    for ($entry = 0; $entry + 20 -le $directory.Size; $entry += 20) {
        $descriptor = Resolve-PeRva $Pe ($directory.Address + $entry) 20
        $lookup = [BitConverter]::ToUInt32($Pe.Bytes, $descriptor)
        $nameAddress = [BitConverter]::ToUInt32($Pe.Bytes, $descriptor + 12)
        $iat = [BitConverter]::ToUInt32($Pe.Bytes, $descriptor + 16)
        if (!$nameAddress -and !$lookup -and !$iat -and
            [BitConverter]::ToUInt64($Pe.Bytes, $descriptor + 4) -eq 0) { return }
        if (!$nameAddress -or !$iat) { throw 'Incomplete import descriptor.' }
        $dll = (Read-PeString $Pe $nameAddress).ToLowerInvariant()
        if (!$lookup) { $lookup = $iat }
        for ($index = 0; ; $index++) {
            $thunk = Resolve-PeRva $Pe ([long] $lookup + 4L * $index) 4
            $value = [BitConverter]::ToUInt32($Pe.Bytes, $thunk)
            if (!$value) {
                if (!$index) { throw "Empty import descriptor for $dll." }
                break
            }
            $symbol = if ($value -ge 2147483648L) {
                '#' + ($value -band 0xffff)
            } else {
                Read-PeString $Pe ($value + 2)
            }
            "$dll!$symbol"
        }
    }
    throw 'Missing import directory terminator.'
}

function Get-ObjdumpImports([string[]] $Lines) {
    $inImports = $false
    $dll = $null
    foreach ($line in $Lines) {
        if ($line -match '^The Import Tables\b') {
            $inImports = $true
            continue
        }
        if (!$inImports) { continue }
        if ($line -match '^The \S|^PE File Base Relocations') { break }
        if ($line -match '^\s*DLL Name:\s*(\S+)\s*$') {
            $dll = $Matches[1].ToLowerInvariant()
            continue
        }
        if ($dll -and $line -match '^\s+([0-9a-f]+)\s+[0-9a-f]+\s+(\S+)\s*$') {
            $address = [Convert]::ToUInt32($Matches[1], 16)
            $symbol = $Matches[2]
            if ($address -ge 2147483648L) { $symbol = '#' + ($address -band 0xffff) }
            "$dll!$symbol"
        }
    }
}

function Confirm-Export([string] $Import, $Exports) {
    $visited = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $current = $Import
    while ($Exports.ContainsKey($current) -and $visited.Add($current)) {
        $forwarder = $Exports[$current]
        if (!$forwarder) { return }
        if ($forwarder -notmatch '^(.+)\.([^.!]+)$') {
            throw "$Import uses invalid forwarder $forwarder."
        }
        $module = $Matches[1].ToLowerInvariant()
        if (!$module.EndsWith('.dll')) { $module += '.dll' }
        $current = "$module!$($Matches[2])"
    }
    if ($visited.Contains($current)) { throw "$Import has a cyclic export forwarder." }
    throw "$Import requires $current, which is absent from the Windows 2000 baseline."
}

$pe = Read-Pe32 $Executable
$bytes = $pe.Bytes
$optional = $pe.Optional
if (($pe.Characteristics -band 0x2002) -ne 2 -or
    [BitConverter]::ToUInt32($bytes, $optional + 40) -ne 5 -or
    [BitConverter]::ToUInt32($bytes, $optional + 48) -ne 5 -or
    [BitConverter]::ToUInt16($bytes, $optional + 68) -ne 2) {
    throw 'Expected an x86 Windows GUI executable with PE OS and subsystem versions 5.0.'
}
$delay = Get-PeDirectory $pe 13
if ($delay.Address -or $delay.Size) { throw 'Delay imports are forbidden.' }

$dump = @(& $Objdump -p $pe.Path)
if ($LASTEXITCODE -ne 0 -or !$dump) { throw 'objdump -p failed.' }
$header = 'Rhapsody import audit', "Executable SHA256: $(Get-Sha256 $pe.Path)"
$header + $dump | Set-Content -LiteralPath $Report -Encoding UTF8

$imports = @(Get-ObjdumpImports $dump)
$fromPe = @(Get-PeImports $pe)
if (!$imports -or $imports.Count -ne $fromPe.Count -or
    (Compare-Object $imports $fromPe -CaseSensitive)) {
    throw 'The objdump import rows do not match the executable import directory.'
}
$approved = 'kernel32.dll', 'user32.dll', 'gdi32.dll', 'comctl32.dll', 'msvcrt.dll',
            'comdlg32.dll', 'advapi32.dll', 'imm32.dll'
foreach ($import in $imports) {
    $name = $import.Split('!')[0]
    if ($name -notin $approved) { throw "Unexpected direct import from $name." }
}
if (!(Test-Path -LiteralPath $Baseline -PathType Leaf)) {
    throw "Windows 2000 export baseline missing at $Baseline. Run mingw32-make baseline with the VM DLLs."
}
$inventory = Get-Content -LiteralPath $Baseline -Raw | ConvertFrom-Json
if ($inventory.Format -ne 1 -or $inventory.OsVersion -notmatch '\b5\.0+\.2195\b') {
    throw 'Expected a Windows 2000 build 2195 baseline inventory.'
}
$exports = [Collections.Generic.Dictionary[string, string]]::new([StringComparer]::Ordinal)
$known = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($module in $inventory.Modules) {
    if (!$known.Add($module.Name) -or $module.SHA256 -notmatch '^[0-9a-f]{64}$' -or !$module.Exports) {
        throw "Invalid module inventory for $($module.Name)."
    }
    $name = $module.Name.ToLowerInvariant()
    foreach ($export in $module.Exports) {
        $exports.Add("$name!#$($export.Ordinal)", $export.Forwarder)
        foreach ($symbol in $export.Names) {
            $exports.Add("$name!$symbol", $export.Forwarder)
        }
    }
}

$failures = @(foreach ($import in $imports) {
    try { Confirm-Export $import $exports } catch { $_.Exception.Message }
})
if ($failures) {
    ('', 'FAILED:', $failures) | Add-Content -LiteralPath $Report
    throw ($failures -join [Environment]::NewLine)
}
$result = "PASS: $($imports.Count) imports present in the Windows 2000 baseline."
('', $result, "Baseline SHA256: $(Get-Sha256 $Baseline)") | Add-Content -LiteralPath $Report
Write-Host $result
