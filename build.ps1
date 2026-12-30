param(
    [ValidateSet('Debug', 'Release')]
    [string] $Configuration = 'Release',
    [string] $Fb2kSdkDir,
    [string] $ColumnsUiSdkDir,
    [string] $WtlIncludeDir,
    [switch] $SkipSdkDownload,
    [switch] $SkipPackage
)

$ErrorActionPreference = 'Stop'
$repoRoot = $PSScriptRoot
$thirdPartyDir = Join-Path $repoRoot 'third-party'
$project = Join-Path $repoRoot 'src\foo_strata.vcxproj'
$downloadTemp = Join-Path $repoRoot '.sdk-downloads'

function Find-VsDevCmd {
    $vsWhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vsWhere) {
        $installPath = & $vsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($installPath) {
            $candidate = Join-Path $installPath 'Common7\Tools\VsDevCmd.bat'
            if (Test-Path -LiteralPath $candidate) { return $candidate }
        }
    }

    foreach ($edition in @('Community', 'Professional', 'Enterprise', 'BuildTools')) {
        $candidate = "C:\Program Files\Microsoft Visual Studio\2022\$edition\Common7\Tools\VsDevCmd.bat"
        if (Test-Path -LiteralPath $candidate) { return $candidate }
    }

    throw "Visual Studio with C++ build tools was not found. Install Visual Studio 2022 (or Build Tools) with the Desktop development with C++ workload and ATL."
}

function Ensure-ThirdPartyDir {
    if (-not (Test-Path -LiteralPath $thirdPartyDir)) {
        New-Item -ItemType Directory -Path $thirdPartyDir -Force | Out-Null
    }
}

function Find-ExistingFb2kSdk {
    if ($Fb2kSdkDir -and (Test-Path -LiteralPath (Join-Path $Fb2kSdkDir 'foobar2000\SDK\foobar2000_SDK.vcxproj'))) {
        return (Resolve-Path -LiteralPath $Fb2kSdkDir).Path
    }
    $dirs = Get-ChildItem -LiteralPath $thirdPartyDir -Directory -Filter 'SDK-*' -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending
    foreach ($dir in $dirs) {
        if (Test-Path -LiteralPath (Join-Path $dir.FullName 'foobar2000\SDK\foobar2000_SDK.vcxproj')) {
            return $dir.FullName
        }
    }
    return $null
}

function Find-ExistingColumnsUiSdk {
    if ($ColumnsUiSdkDir -and (Test-Path -LiteralPath (Join-Path $ColumnsUiSdkDir 'columns_ui-sdk-public.vcxproj'))) {
        return (Resolve-Path -LiteralPath $ColumnsUiSdkDir).Path
    }
    $candidate = Join-Path $thirdPartyDir 'columns_ui-sdk'
    if (Test-Path -LiteralPath (Join-Path $candidate 'columns_ui-sdk-public.vcxproj')) {
        return $candidate
    }
    return $null
}

function Find-ExistingWtlInclude {
    if ($WtlIncludeDir -and (Test-Path -LiteralPath (Join-Path $WtlIncludeDir 'atlapp.h'))) {
        return (Resolve-Path -LiteralPath $WtlIncludeDir).Path
    }
    $dirs = Get-ChildItem -LiteralPath $thirdPartyDir -Directory -Filter 'WTL*' -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending
    foreach ($dir in $dirs) {
        $inc = Join-Path $dir.FullName 'Include'
        if (Test-Path -LiteralPath (Join-Path $inc 'atlapp.h')) {
            return $inc
        }
    }
    return $null
}

function Ensure-DownloadTemp {
    if (-not (Test-Path -LiteralPath $downloadTemp)) {
        New-Item -ItemType Directory -Path $downloadTemp -Force | Out-Null
    }
}

function Expand-ArchiveAuto {
    param([string] $ArchivePath, [string] $Destination)
    $ext = [IO.Path]::GetExtension($ArchivePath).ToLowerInvariant()
    if ($ext -eq '.zip') {
        Expand-Archive -LiteralPath $ArchivePath -DestinationPath $Destination -Force
        return
    }

    $sevenZip = Get-Command 7z -ErrorAction SilentlyContinue
    if (-not $sevenZip) {
        foreach ($p in @('C:\Program Files\7-Zip\7z.exe', 'C:\Program Files (x86)\7-Zip\7z.exe')) {
            if (Test-Path -LiteralPath $p) { $sevenZip = @{ Source = $p }; break }
        }
    }
    if ($sevenZip) {
        & $sevenZip.Source x $ArchivePath "-o$Destination" -y | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "7-Zip failed to extract $ArchivePath" }
        return
    }

    throw "Downloaded archive '$ArchivePath' requires 7-Zip to extract. Install 7-Zip or extract it manually into '$Destination'."
}

function Download-ColumnsUiSdk {
    Ensure-ThirdPartyDir
    $dest = Join-Path $thirdPartyDir 'columns_ui-sdk'
    Write-Host "Downloading Columns UI SDK..."
    if (Get-Command git -ErrorAction SilentlyContinue) {
        git clone --depth 1 https://github.com/reupen/columns_ui-sdk.git $dest
        if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath (Join-Path $dest 'columns_ui-sdk-public.vcxproj'))) {
            return $dest
        }
        Write-Warning "git clone failed; falling back to GitHub zip archive."
        if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
    }

    Ensure-DownloadTemp
    $zip = Join-Path $downloadTemp 'columns_ui-sdk.zip'
    Invoke-WebRequest -Uri 'https://github.com/reupen/columns_ui-sdk/archive/refs/heads/main.zip' -OutFile $zip -UseBasicParsing
    $extractRoot = Join-Path $downloadTemp 'columns_ui-sdk-extract'
    if (Test-Path -LiteralPath $extractRoot) { Remove-Item -LiteralPath $extractRoot -Recurse -Force }
    Expand-ArchiveAuto -ArchivePath $zip -Destination $extractRoot
    $inner = Get-ChildItem -LiteralPath $extractRoot -Directory | Select-Object -First 1
    if (-not $inner) { throw "Failed to locate extracted Columns UI SDK folder." }
    Move-Item -LiteralPath $inner.FullName -Destination $dest
    return $dest
}

function Download-Fb2kSdk {
    Ensure-ThirdPartyDir
    Write-Host "Looking up latest foobar2000 SDK from https://www.foobar2000.org/SDK ..."
    $page = Invoke-WebRequest -Uri 'https://www.foobar2000.org/SDK' -UseBasicParsing
    $match = [regex]::Match($page.Content, 'href=["'']([^"'']*SDK-\d{4}-\d{2}-\d{2}\.(?:zip|7z))["'']', [Text.RegularExpressions.RegexOptions]::IgnoreCase)
    if (-not $match.Success) {
        throw "Could not find a foobar2000 SDK archive link on https://www.foobar2000.org/SDK. Download it manually and extract it into '$thirdPartyDir'."
    }
    $relUrl = $match.Groups[1].Value
    $sdkUrl = if ($relUrl -match '^https?://') { $relUrl } else { [Uri]::new([Uri]'https://www.foobar2000.org/SDK', $relUrl).AbsoluteUri }
    $fileName = [IO.Path]::GetFileName(([Uri]$sdkUrl).AbsolutePath)
    $folderName = [IO.Path]::GetFileNameWithoutExtension($fileName)

    Ensure-DownloadTemp
    $archive = Join-Path $downloadTemp $fileName
    Write-Host "Downloading $sdkUrl ..."
    Invoke-WebRequest -Uri $sdkUrl -OutFile $archive -UseBasicParsing

    $extractRoot = Join-Path $downloadTemp 'fb2k-extract'
    if (Test-Path -LiteralPath $extractRoot) { Remove-Item -LiteralPath $extractRoot -Recurse -Force }
    Expand-ArchiveAuto -ArchivePath $archive -Destination $extractRoot

    $found = Get-ChildItem -LiteralPath $extractRoot -Recurse -Filter 'foobar2000_SDK.vcxproj' | Select-Object -First 1
    if (-not $found) { throw "Extracted foobar2000 SDK does not contain foobar2000_SDK.vcxproj." }
    # foobar2000_SDK.vcxproj lives at <sdkRoot>\foobar2000\SDK\foobar2000_SDK.vcxproj
    $sdkSourceRoot = (Resolve-Path (Join-Path $found.Directory.FullName '..\..')).Path
    $dest = Join-Path $thirdPartyDir $folderName
    if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
    Move-Item -LiteralPath $sdkSourceRoot -Destination $dest
    return $dest
}

function Download-Wtl {
    Ensure-ThirdPartyDir
    Write-Host "Downloading WTL from SourceForge..."
    Ensure-DownloadTemp
    $zip = Join-Path $downloadTemp 'wtl.zip'
    $urls = @(
        'https://sourceforge.net/projects/wtl/files/WTL%2010/WTL%2010.0.1/WTL10_01_Release.zip/download',
        'https://sourceforge.net/projects/wtl/files/latest/download'
    )
    $downloaded = $false
    foreach ($url in $urls) {
        try {
            Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing -MaximumRedirection 10 `
                -Headers @{ 'User-Agent' = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64)' }
            # Verify it is actually a ZIP archive (PK header) rather than an HTML interstitial page
            $header = [IO.File]::ReadAllBytes($zip)
            if ($header.Length -gt 4 -and $header[0] -eq 0x50 -and $header[1] -eq 0x4B) {
                $downloaded = $true
                break
            }
        } catch {
            Write-Warning "Failed to download WTL from $url : $($_.Exception.Message)"
        }
    }
    if (-not $downloaded) {
        throw "Could not download WTL automatically from SourceForge. Download it manually from https://sourceforge.net/projects/wtl/ and extract it into '$thirdPartyDir'."
    }

    $extractRoot = Join-Path $downloadTemp 'wtl-extract'
    if (Test-Path -LiteralPath $extractRoot) { Remove-Item -LiteralPath $extractRoot -Recurse -Force }
    Expand-ArchiveAuto -ArchivePath $zip -Destination $extractRoot

    $headerFile = Get-ChildItem -LiteralPath $extractRoot -Recurse -Filter 'atlapp.h' | Select-Object -First 1
    if (-not $headerFile) { throw "Extracted WTL archive does not contain Include\atlapp.h." }
    $wtlSourceRoot = $headerFile.Directory.Parent.FullName
    $destName = if ($wtlSourceRoot -eq $extractRoot) { 'WTL' } else { [IO.Path]::GetFileName($wtlSourceRoot) }
    $dest = Join-Path $thirdPartyDir $destName
    if (Test-Path -LiteralPath $dest) { Remove-Item -LiteralPath $dest -Recurse -Force }
    Move-Item -LiteralPath $wtlSourceRoot -Destination $dest
    return (Join-Path $dest 'Include')
}

function New-Fb2kComponentPackage {
    param([string] $DllPath, [string] $OutputPath)
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    if (Test-Path -LiteralPath $OutputPath) {
        Remove-Item -LiteralPath $OutputPath -Force
    }
    $archive = [System.IO.Compression.ZipFile]::Open($OutputPath, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $archive,
            $DllPath,
            'x64/foo_strata.dll',
            [System.IO.Compression.CompressionLevel]::Optimal
        ) | Out-Null
    } finally {
        $archive.Dispose()
    }
}

$vsDevCmd = Find-VsDevCmd

$resolvedFb2k = Find-ExistingFb2kSdk
if (-not $resolvedFb2k) {
    if ($SkipSdkDownload) { throw "foobar2000 SDK not found in '$thirdPartyDir'. Download from https://www.foobar2000.org/SDK or re-run without -SkipSdkDownload." }
    $resolvedFb2k = Download-Fb2kSdk
}

$resolvedCui = Find-ExistingColumnsUiSdk
if (-not $resolvedCui) {
    if ($SkipSdkDownload) { throw "Columns UI SDK not found in '$thirdPartyDir'. Clone https://github.com/reupen/columns_ui-sdk or re-run without -SkipSdkDownload." }
    $resolvedCui = Download-ColumnsUiSdk
}

$resolvedWtl = Find-ExistingWtlInclude
if (-not $resolvedWtl) {
    if ($SkipSdkDownload) { throw "WTL Include directory not found in '$thirdPartyDir'. Download from https://sourceforge.net/projects/wtl/ or re-run without -SkipSdkDownload." }
    $resolvedWtl = Download-Wtl
}

if (Test-Path -LiteralPath $downloadTemp) {
    Remove-Item -LiteralPath $downloadTemp -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Host "Using Visual Studio:  $vsDevCmd"
Write-Host "Using foobar2000 SDK: $resolvedFb2k"
Write-Host "Using Columns UI SDK: $resolvedCui"
Write-Host "Using WTL Include:    $resolvedWtl"

$env:CL = "/I`"$resolvedWtl`" /I`"$resolvedFb2k`" /I`"$(Join-Path $resolvedFb2k 'foobar2000')`""
$cmd = '"{0}" -arch=amd64 -host_arch=amd64 >nul && msbuild "{1}" /m /p:Configuration={2} /p:Platform=x64 /p:Fb2kSdkDir="{3}" /p:ColumnsUiSdkDir="{4}" /p:WtlIncludeDir="{5}" /v:minimal' -f `
    $vsDevCmd, $project, $Configuration, $resolvedFb2k, $resolvedCui, $resolvedWtl
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$outDir = Join-Path $repoRoot "src\bin\x64\$Configuration"
$dllPath = Join-Path $outDir 'foo_strata.dll'
Write-Host "Built: $dllPath"

if (-not $SkipPackage) {
    $packagePath = Join-Path $outDir 'foo_strata.fb2k-component'
    New-Fb2kComponentPackage -DllPath $dllPath -OutputPath $packagePath
    Write-Host "Packaged: $packagePath"
}
