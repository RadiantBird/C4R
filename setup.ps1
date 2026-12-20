$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

# SHA-256 from the official LLVM release assets:
# https://github.com/llvm/llvm-project/releases/expanded_assets/llvmorg-21.1.8
$release = @{
    Version = '21.1.8'
    Url = 'https://github.com/llvm/llvm-project/releases/download/llvmorg-21.1.8/clang%2Bllvm-21.1.8-x86_64-pc-windows-msvc.tar.xz'
    Sha256 = '749d22f565fcd5718dbed06512572d0e5353b502c03fe1f7f17ee8b8aca21a47'
}

$toolchain = Join-Path $PSScriptRoot 'toolchain'
$destination = Join-Path $toolchain 'llvm'
$installed = $false

function Test-LlvmInstallation([string] $directory) {
    $clang = Join-Path $directory 'bin\clang.exe'
    $lld = Join-Path $directory 'bin\lld-link.exe'
    $headers = Join-Path $directory 'include'
    $resources = Join-Path $directory 'lib\clang\21\include\stddef.h'
    if (-not (Test-Path -LiteralPath $clang -PathType Leaf) -or
        -not (Test-Path -LiteralPath $lld -PathType Leaf) -or
        -not (Test-Path -LiteralPath $headers -PathType Container) -or
        -not (Test-Path -LiteralPath $resources -PathType Leaf)) {
        return $false
    }
    try {
        $version = & $clang --version 2>&1
        if ($LASTEXITCODE -ne 0 -or ($version -join "`n") -notmatch ('clang version ' + [regex]::Escape($release.Version) + '(\s|$)')) {
            return $false
        }
        $lldVersion = & $lld --version 2>&1
        if ($LASTEXITCODE -ne 0 -or ($lldVersion -join "`n") -notmatch ('LLD ' + [regex]::Escape($release.Version) + '(\s|$)')) {
            return $false
        }
        return $true
    }
    catch {
        return $false
    }
}

try {
    New-Item -ItemType Directory -Path $toolchain -Force | Out-Null
    if (Test-LlvmInstallation $destination) {
        Write-Host "LLVM $($release.Version) is already installed."
        exit 0
    }

    $work = Join-Path $toolchain ('.setup-' + [guid]::NewGuid().ToString('N'))
    $archive = Join-Path $work 'llvm.tar.xz'
    $staging = Join-Path $work 'llvm'
    $backup = Join-Path $work 'previous-llvm'
    New-Item -ItemType Directory -Path $staging -Force | Out-Null
    Write-Host "Downloading LLVM $($release.Version)..."
    & curl.exe --fail --location --retry 2 --speed-limit 1024 --speed-time 60 --output $archive $release.Url
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to download the LLVM archive.'
    }
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $release.Sha256) {
        throw 'LLVM archive SHA-256 does not match the official release.'
    }
    & tar.exe -xf $archive -C $staging --strip-components 1
    if ($LASTEXITCODE -ne 0) {
        throw 'Failed to extract the LLVM archive.'
    }
    if (-not (Test-LlvmInstallation $staging)) {
        throw 'Extracted LLVM installation is incomplete or has the wrong version.'
    }
    $hadPrevious = Test-Path -LiteralPath $destination
    if ($hadPrevious) {
        Move-Item -LiteralPath $destination -Destination $backup
    }
    try {
        Move-Item -LiteralPath $staging -Destination $destination
        if (-not (Test-LlvmInstallation $destination)) {
            throw 'Installed LLVM failed validation.'
        }
        $installed = $true
    }
    catch {
        if (Test-Path -LiteralPath $destination) {
            Remove-Item -LiteralPath $destination -Recurse -Force
        }
        if ($hadPrevious) {
            Move-Item -LiteralPath $backup -Destination $destination
        }
        throw
    }
    Write-Host "LLVM $($release.Version) installed successfully."
}
catch {
    Write-Error $_
    exit 1
}
finally {
    if ($work -and -not $installed -and (Test-Path -LiteralPath $backup)) {
        Write-Warning "Previous LLVM installation remains at $backup; restore it manually."
    }
    elseif ($work -and (Test-Path -LiteralPath $work)) {
        Remove-Item -LiteralPath $work -Recurse -Force
    }
}
