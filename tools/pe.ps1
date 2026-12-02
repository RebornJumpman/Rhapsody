function Get-Sha256([string] $Path) {
    $file = Get-Item -LiteralPath $Path
    $stream = [IO.File]::OpenRead($file.FullName)
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '')
    } finally {
        $sha.Dispose()
        $stream.Dispose()
    }
}

function Read-Pe32([string] $Path) {
    $file = Get-Item -LiteralPath $Path
    $bytes = [IO.File]::ReadAllBytes($file.FullName)
    if ($bytes.Length -lt 64 -or [BitConverter]::ToUInt16($bytes, 0) -ne 0x5a4d) {
        throw "Invalid DOS header in ${Path}."
    }
    $header = [BitConverter]::ToInt32($bytes, 0x3c)
    if ($header -lt 64 -or $header -gt $bytes.Length - 24 -or
        [BitConverter]::ToUInt32($bytes, $header) -ne 0x4550) {
        throw "Invalid PE header in ${Path}."
    }
    $optional = $header + 24
    $optionalSize = [BitConverter]::ToUInt16($bytes, $header + 20)
    $sectionCount = [BitConverter]::ToUInt16($bytes, $header + 6)
    if ($optionalSize -lt 96 -or $optional + $optionalSize + $sectionCount * 40 -gt $bytes.Length -or
        [BitConverter]::ToUInt16($bytes, $optional) -ne 0x10b -or
        [BitConverter]::ToUInt16($bytes, $header + 4) -ne 0x14c) {
        throw "Expected an x86 PE32 image in ${Path}."
    }
    $directoryCount = [BitConverter]::ToUInt32($bytes, $optional + 92)
    if ($directoryCount -gt [Math]::Floor(($optionalSize - 96) / 8)) {
        throw "Invalid PE32 data directories in ${Path}."
    }
    $sections = @(for ($i = 0; $i -lt $sectionCount; $i++) {
        $section = $optional + $optionalSize + 40 * $i
        @{
            Address = [BitConverter]::ToUInt32($bytes, $section + 12)
            Size = [BitConverter]::ToUInt32($bytes, $section + 16)
            Offset = [BitConverter]::ToUInt32($bytes, $section + 20)
        }
    })
    return @{
        Bytes = $bytes
        DirectoryCount = $directoryCount
        Optional = $optional
        Sections = $sections
        Characteristics = [BitConverter]::ToUInt16($bytes, $header + 22)
        Path = $file.FullName
    }
}

function Get-PeDirectory($Pe, [int] $Index) {
    if ($Index -ge $Pe.DirectoryCount) {
        return @{ Address = 0; Size = 0 }
    }
    $offset = $Pe.Optional + 96 + 8 * $Index
    return @{
        Address = [BitConverter]::ToUInt32($Pe.Bytes, $offset)
        Size = [BitConverter]::ToUInt32($Pe.Bytes, $offset + 4)
    }
}

function Resolve-PeRva($Pe, [long] $Rva, [long] $Length) {
    foreach ($section in $Pe.Sections) {
        $delta = $Rva - $section.Address
        if ($delta -ge 0 -and $delta + $Length -le $section.Size -and
            [long] $section.Offset + $delta + $Length -le $Pe.Bytes.Length) {
            return [int] ($section.Offset + $delta)
        }
    }
    throw "Invalid PE address $Rva in $($Pe.Path)."
}

function Read-PeString($Pe, [long] $Rva) {
    $offset = Resolve-PeRva $Pe $Rva 1
    $end = [Array]::IndexOf($Pe.Bytes, [byte] 0, $offset)
    if ($end -lt 0) {
        throw "Unterminated PE string in $($Pe.Path)."
    }
    $null = Resolve-PeRva $Pe $Rva ($end - $offset + 1)
    return [Text.Encoding]::ASCII.GetString($Pe.Bytes, $offset, $end - $offset)
}
