#requires -Version 7.2
# 由两个动作组成：先在 build 中安装并做独立消费者验证，再发布同一批字节。
# 不构建产品、不切 current、不删除或覆盖已有目录。每次使用新的工作目录名。
[CmdletBinding(DefaultParameterSetName='Prepare')]
param(
    [Parameter(Mandatory, ParameterSetName='Prepare')][switch]$Prepare,
    [Parameter(Mandatory, ParameterSetName='Publish')][switch]$Publish,
    [ValidatePattern('^[a-zA-Z0-9][a-zA-Z0-9_-]{0,47}$')][string]$RunName='sdk-candidate'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$build = Join-Path $repo 'build/windows-v143-sdk'
$work = Join-Path $repo "build/$RunName"
$stage = Join-Path $work 'package'
$receipt = Join-Path $work 'verified.json'
$dest = Join-Path $repo 'sdk/candidate'
$configs = @('Release', 'Debug')

function Assert-PlainPath([string]$Directory) {
    if (Test-Path -LiteralPath $Directory) {
        $item = Get-Item -LiteralPath $Directory -Force
        if (!$item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Not a plain directory: $Directory"
        }
    }
}

function Run-Command([string]$Program, [string[]]$Options) {
    Write-Host ">> $Program $($Options -join ' ')"
    & $Program @Options
    $exit = $LASTEXITCODE
    Write-Host "direct=$exit"
    if ($exit -ne 0) { throw "$Program failed: $exit" }
}

function Hash([string]$File) {
    return (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash.ToLowerInvariant()
}

# 只对白名单内实际参与编译/安装的源码登记身份，不扫描私有协议或用户目录。
function Source-Stamp {
    $paths = @('CMakeLists.txt','CMakePresets.json','cmake/PAEConfig.cmake.in',
        'cmake/PaeSdkInstall.cmake','cmake/PaeYyjson.cmake','docs/sdk/README.md',
        'scripts/export_candidate.ps1','third_party/rapidyaml/rapidyaml.hpp',
        'third_party/rapidyaml/LICENSE.txt','third_party/rapidyaml/THIRD_PARTY_NOTICES.txt',
        'third_party/yyjson/LICENSE','schema/pae.schema.json','schema/pae_yaml_profile_v0.1.md',
        'schema/protocol_plan_execution_semantics_v0.1.md','schema/strict_json_profile_v0.1.md',
        'examples/config/synthetic_lab_exchange_slice.pae.json',
        'examples/config/synthetic_stream_framing_slice.pae.json',
        'examples/config/synthetic_ascii_text_slice.pae.json',
        'examples/config/synthetic_ascii_stream_slice.pae.json')
    $roots = @('src/config_compiler','src/config_frontend_yaml','src/protocol_core',
        'src/protocol_framing','src/protocol_plan','src/public_api','include/pae',
        'examples/learning_workbench','examples/yaml_sdk_consumer','examples/getting_started',
        'examples/public_api_sdk_consumer','third_party/yyjson')
    foreach ($root in $roots) {
        $paths += @(Get-ChildItem -LiteralPath (Join-Path $repo $root) -File -Recurse |
            Where-Object { $_.Extension -in '.h','.hpp','.cpp','.c','.md','.txt','.json','.yaml' } |
            ForEach-Object { [IO.Path]::GetRelativePath($repo, $_.FullName).Replace('\','/') })
    }
    $rows = foreach ($path in ($paths | Sort-Object -Unique)) {
        "$path $(Hash (Join-Path $repo $path))"
    }
    $bytes = [Text.Encoding]::UTF8.GetBytes($rows -join "`n")
    return [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()
}

function Files-In([string]$Root) {
    $items = @(Get-ChildItem -LiteralPath $Root -Recurse -Force | Sort-Object FullName)
    foreach ($item in $items) {
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected link' }
        if (!$item.PSIsContainer) {
            $relative = [IO.Path]::GetRelativePath($Root,$item.FullName).Replace('\','/')
            [ordered]@{ path=$relative; bytes=$item.Length; sha256=(Hash $item.FullName) }
        }
    }
}

foreach ($folder in @($repo, "$repo/build", $build, $work, $stage, "$repo/sdk")) {
    Assert-PlainPath $folder
}
if (Test-Path -LiteralPath $dest) { throw 'sdk/candidate already exists; will not overwrite' }

if ($Prepare) {
    if (Test-Path -LiteralPath $work) { throw 'Choose an unused -RunName and keep previous evidence' }
    $cache = Get-Content -LiteralPath "$build/CMakeCache.txt" -Encoding utf8
    foreach ($expected in @('BUILD_SHARED_LIBS:BOOL=ON','PAE_ENABLE_YAML:BOOL=ON',
        'PAE_BUILD_TESTING:BOOL=OFF','PAE_BUILD_EXAMPLES:BOOL=OFF','PAE_BUILD_TOOLS:BOOL=OFF',
        'PAE_BUILD_LAB:BOOL=OFF','CMAKE_GENERATOR_PLATFORM:INTERNAL=x64',
        'CMAKE_GENERATOR_TOOLSET:INTERNAL=v143,version=14.44.35207')) {
        if ($cache -notcontains $expected) { throw "Expected SDK profile: $expected" }
    }
    # 公开示例目录可整体安装；只要出现未登记的协议文件，就停止导出。
    $allowedAssets = @('assets/binary.pae.yaml','assets/text.pae.json')
    $demo = Join-Path $repo 'examples/learning_workbench'
    foreach ($item in (Get-ChildItem -LiteralPath $demo -Recurse -File -Force)) {
        $relative = [IO.Path]::GetRelativePath($demo,$item.FullName).Replace('\','/')
        if ($item.Extension -in '.json','.yaml','.hex' -and $relative -cnotin $allowedAssets) {
            throw 'Unexpected protocol asset in learning_workbench'
        }
    }
    $identity = Source-Stamp
    $headId = git -C $repo rev-parse HEAD
    if ($LASTEXITCODE -ne 0) { throw 'Missing Git identity' }
    $changes = git -C $repo --no-optional-locks status --porcelain --untracked-files=normal
    if ($LASTEXITCODE -ne 0) { throw 'Cannot check Git status' }

    foreach ($cfg in $configs) {
        $pkg = Join-Path $stage $cfg
        $consumer = Join-Path $work "consumer-$cfg"
        Run-Command 'cmake' @('--install',$build,'--config',$cfg,'--prefix',$pkg)
        if ((Hash "$build/bin/$cfg/pae.dll") -ne (Hash "$pkg/bin/pae.dll")) {
            throw "Installed DLL does not match $cfg"
        }
        Run-Command 'cmake' @('-S',"$pkg/examples/learning_workbench",'-B',$consumer,
            '-G','Visual Studio 18 2026','-A','x64','-T','v143,version=14.44.35207',
            "-DPAE_DIR=$pkg/lib/cmake/PAE","-DCMAKE_CONFIGURATION_TYPES=$cfg")


        Run-Command 'cmake' @('--build',$consumer,'--config',$cfg,'--parallel','2','--','/nr:false')
        Run-Command 'cmake' @("-DPUBLIC_INCLUDE_DIR=$pkg/include",'-P',"$repo/tests/public_api/verify_public_headers.cmake")
        if ((Hash "$consumer/$cfg/pae.dll") -ne (Hash "$pkg/bin/pae.dll")) {
            throw "Consumer DLL does not match $cfg"
        }

        # 从安装包构建的示例连同两份合成输入交付，运行时不读源码树。
        $exe = 'pae_learning_workbench.exe'
        [IO.File]::Copy("$consumer/$cfg/$exe","$pkg/bin/$exe")
        [void][IO.Directory]::CreateDirectory("$pkg/bin/assets")
        foreach ($asset in @('binary.pae.yaml', 'text.pae.json')) {
            [IO.File]::Copy("$consumer/$cfg/assets/$asset","$pkg/bin/assets/$asset")
        }
        $output = @(Run-Command "$pkg/bin/$exe" @())
        $output | ForEach-Object { Write-Host $_ }
        if ($output -notcontains 'PAE SDK 0.2.0' -or $output[-1] -ne 'PAE_LEARNING_WORKBENCH_PASS') {
            throw "Incomplete $cfg learning workbench result"
        }
    }

    if ($identity -ne (Source-Stamp)) { throw 'Source changed while preparing package' }
    $manifest = [ordered]@{
        format = 1
        status = 'candidate_human_review_pending'
        version = '0.2.0'
        platform = 'Windows-x64'
        toolset = 'v143,version=14.44.35207'
        standard = 'C++20'
        library = 'SHARED'
        yaml_frontend = 'STATIC'
        configurations = $configs
        created_utc = [DateTime]::UtcNow.ToString('o')
        base_commit = $headId
        working_tree_dirty = [bool]$changes
        source_inputs_sha256 = $identity
        checks = @('consumer_debug','consumer_release','public_headers','dll_match','workbench')
        files = @(Files-In $stage)
    }
    $manifest | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath "$stage/manifest.json" -Encoding utf8
    @{manifest_sha256=(Hash "$stage/manifest.json")} | ConvertTo-Json |
        Set-Content -LiteralPath $receipt -Encoding utf8
    Write-Host "Prepared $stage : $($manifest.files.Count) verified files; review before -Publish"
    return
}


# 发布只复核同一批已验证文件，避免两次安装之间混入其他构建。
if (!$Publish -or !(Test-Path -LiteralPath $receipt -PathType Leaf)) { throw 'Run -Prepare first' }
$proof = Get-Content -LiteralPath $receipt -Raw -Encoding utf8 | ConvertFrom-Json
if ($proof.manifest_sha256 -ne (Hash "$stage/manifest.json")) { throw 'Manifest changed' }
$manifest = Get-Content -LiteralPath "$stage/manifest.json" -Raw -Encoding utf8 | ConvertFrom-Json
if ($manifest.source_inputs_sha256 -ne (Source-Stamp)) { throw 'Source changed; do not publish' }
$files = @(Files-In $stage | Where-Object { $_.path -cne 'manifest.json' })
if ($files.Count -ne $manifest.files.Count) { throw 'Package file count changed' }
for ($i = 0; $i -lt $files.Count; ++$i) {
    if ($files[$i].path -cne $manifest.files[$i].path -or
        $files[$i].sha256 -ne $manifest.files[$i].sha256) { throw "Package mismatch at file $i" }
}
[void][IO.Directory]::CreateDirectory("$repo/sdk")
[IO.Directory]::Move([IO.Path]::GetFullPath($stage),[IO.Path]::GetFullPath($dest))
Write-Host "PAE_CANDIDATE_READY $dest manifest sha256=$($proof.manifest_sha256)"
