$ErrorActionPreference = 'Stop'

$limit = 10000000
$output = Join-Path $PSScriptRoot 'out'
$protocol = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'src/taskbar/background_protocol.hpp')
if ($protocol -notmatch 'BackgroundModule\s*=\s*L"(DockadiaTaskbarScene\d+\.dll)"') {
    throw 'Could not identify the taskbar extension declared by the source.'
}
$extension = $Matches[1]
$files = [ordered]@{
    'Dockadia.exe' = Join-Path $output 'Dockadia.exe'
    $extension = Join-Path $output $extension
    'LICENSE' = Join-Path $PSScriptRoot 'LICENSE'
}
foreach ($file in $files.Values) {
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing package file: $file" }
}

Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$name = 'Dockadia-Windows11-x64-Portable'
$temp = Join-Path $output "$name.$([Guid]::NewGuid().ToString('N')).zip"
try {
    $archive = [IO.Compression.ZipFile]::Open($temp, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($entry in $files.GetEnumerator()) {
            [IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $archive, $entry.Value, "Dockadia/$($entry.Key)", [IO.Compression.CompressionLevel]::Optimal) | Out-Null
        }
    } finally {
        $archive.Dispose()
    }

    $bytes = (Get-Item -LiteralPath $temp).Length
    if ($bytes -ge $limit) {
        $candidate = Join-Path $output "$name.candidate.zip"
        Move-Item -LiteralPath $temp -Destination $candidate -Force
        throw "Portable ZIP is $bytes bytes and must be smaller than $limit bytes. Candidate saved to $candidate"
    }

    $package = Join-Path $output "$name.zip"
    Move-Item -LiteralPath $temp -Destination $package -Force
    "$package ($bytes bytes)"
} finally {
    if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp }
}
