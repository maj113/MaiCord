#requires -Version 5.1
# Builds MaiCord.exe in ..\MaiCord-build\Release, audits it and, with -Test, builds and runs the temporary test suite. Every run
# ends with the build directory holding only the client, its runtime assets and the CMake cache (in cmake).
[CmdletBinding()]
param(
    [switch]$Test,
    # Build the updater disabled: the built client never checks for or downloads a release.
    [switch]$NoUpdater,
    # Builds the client with the test-only environment switches (include/maicord/core/test_hook.hpp: MAICORD_TEST_SERVER and
    # MAICORD_TEST_CA_FILE point it at tools/fake_discord_server.py). Not a shipping build, and it replaces the client in
    # the build directory: the next run without -TestHooks rebuilds the shipping one. Builds the client alone.
    [switch]$TestHooks,
    # Tests use the MaiCord.exe already in the build directory (e.g. a running client) instead of building and auditing
    # it; with -ClientWaitSeconds they wait up to that long for it to appear (CI copies it in while the tests build).
    [switch]$SkipClient,
    [ValidateRange(0, 3600)][int]$ClientWaitSeconds = 0,
    # Only these tests (with -Test). The client links and is audited only when one of them uses it (the manifest's
    # "client" column), or with -SizeReport; the other tests do not wait for the client's objects.
    [string[]]$TestNames = @(),
    # CI shards (maicord-tests.txt, written by CMake): app = tests whose
    # executable links the application core or a shipping library or runs the
    # shipping client; core = the rest.
    [string[]]$TestShard = @(),
    # CTest labels to skip, e.g. tests that need a hardware GPU or a display.
    [string[]]$ExcludeTestLabels = @(),
    # The local workflow requires 20 s; slower CI runners pass a longer deadline.
    [ValidateRange(1, 600)][int]$TestDeadlineSeconds = 20,
    # Multiplies every per-test CTest timeout (slower CI runners).
    [ValidateRange(1, 20)][int]$TestTimeoutScale = 1,
    # UI probes write their BMP frames here; by default captures stay off.
    [string]$ProbeCaptureDirectory = '',
    # Adds the WASAPI playback and capture contracts (needs audio endpoints).
    [switch]$AudioPlaybackProbe,
    # tools/perf/run_perf.ps1 calls these: -PerfProbe builds the offline
    # MaiCordPerfProbe, -StartupProbe a startup-measuring client (restored
    # afterwards); both run run_perf.ps1 -Execute with -PerfArguments.
    [switch]$PerfProbe,
    [switch]$StartupProbe,
    # Print shipping PE sections and linker-map code extents before cleanup.
    [switch]$SizeReport,
    # The LLVM toolchain directory: clang-cl, lld-link and llvm-lib (default: $env:MAICORD_LLVM_BIN, else the release
    # pinned in tools/llvm_toolchain.json, fetched once into %LOCALAPPDATA%\MaiCord-toolchain). Another toolchain
    # directory reconfigures the build directory from scratch.
    [string]$LlvmBin = '',
    # Development only: keep objects, the ninja state and compile_commands.json for incremental builds and
    # tools/check_sources.py. The next run without it restores the client-only build directory. A kept run skips the
    # configure when nothing it reads changed (Get-ConfigureKey).
    [switch]$KeepIntermediates,
    [hashtable]$PerfArguments = @{}
)

$ErrorActionPreference = 'Stop'
$split = { param($values) @($values | ForEach-Object { $_ -split ',' } | Where-Object { $_ }) }
$TestNames = & $split $TestNames
$TestShard = & $split $TestShard
$ExcludeTestLabels = & $split $ExcludeTestLabels
if (!$Test -and ($TestNames -or $TestShard -or $ProbeCaptureDirectory -or $AudioPlaybackProbe -or $ClientWaitSeconds)) {
    throw '-TestNames, -TestShard, -ProbeCaptureDirectory, -AudioPlaybackProbe and -ClientWaitSeconds require -Test.'
}
if ($SkipClient -and !$Test -and !$PerfProbe) { throw '-SkipClient requires -Test or -PerfProbe.' }
if ($ClientWaitSeconds -and !$SkipClient) { throw '-ClientWaitSeconds requires -SkipClient.' }
if ($TestHooks -and ($Test -or $PerfProbe -or $StartupProbe)) { throw '-TestHooks builds the client alone: it cannot be combined with -Test, -PerfProbe or -StartupProbe.' }
if (@($Test, $PerfProbe, $StartupProbe | Where-Object { $_ }).Count -gt 1) { throw '-Test, -PerfProbe and -StartupProbe are separate runs.' }
if ($StartupProbe -and $SkipClient) { throw '-StartupProbe builds its own client.' }
if ($TestShard | Where-Object { $_ -cnotin 'app', 'core' }) { throw "Unknown test shard in: $($TestShard -join ', ')" }
if ($TestNames | Where-Object { $_ -notmatch '^[A-Za-z0-9_.+-]+$' }) { throw "Invalid test name in: $($TestNames -join ', ')" }
if ($AudioPlaybackProbe -and $TestNames) { $TestNames += 'maicord_account_audio_playback' }

$repository = Split-Path -Parent $PSScriptRoot
$release = [IO.Path]::GetFullPath("$repository\..\MaiCord-build\Release")
# The CMake tree (CMakePresets.json). The images and runtime assets go to $release.
$build = Join-Path $release 'cmake'
$client = Join-Path $release 'MaiCord.exe'
$mutex = [Threading.Mutex]::new($false, (& "$PSScriptRoot\build_lock_name.ps1" $release))
$locked = $false
. (Join-Path $PSScriptRoot 'enter_build_environment.ps1') -LlvmBin $LlvmBin
$toolchainOptions = @("-DCMAKE_C_COMPILER=$llvm\clang-cl.exe", "-DCMAKE_CXX_COMPILER=$llvm\clang-cl.exe",
    "-DCMAKE_LINKER=$llvm\lld-link.exe", "-DCMAKE_AR=$llvm\llvm-lib.exe", "-DCMAKE_ASM_MASM_COMPILER=$msvc\bin\Hostx64\x64\ml64.exe")

function Invoke-Native([string]$Command, [string[]]$Arguments) {
    & $Command @Arguments
    if ($LASTEXITCODE) { throw "$Command failed ($LASTEXITCODE): $($Arguments[0..3] -join ' ') ..." }
}
$configureKey = Join-Path $build 'maicord-configure-key.txt'
function Get-ConfigureOptions([string[]]$Options) {
    if ($NoUpdater) { $Options += '-DMAICORD_UPDATE_REPOSITORY=', '-DMAICORD_UPDATE_PUBLIC_KEY=' }
    $Options += "-DCMAKE_EXPORT_COMPILE_COMMANDS=$(if ($KeepIntermediates) { 'ON' } else { 'OFF' })"
    # The kept cache holds the release identity of the last configure (cmake/update_config.cmake): the environment and
    # -NoUpdater set it again for each run, as for a new cache.
    @('-S', $repository, '--preset', 'x64-release', '-U', 'MAICORD_UPDATE_*', '-U', 'MAICORD_PLUGIN_CATALOG_*') +
        $toolchainOptions + $Options
}
function Invoke-Configure([string[]]$Options) {
    Remove-Item -LiteralPath $configureKey -ErrorAction SilentlyContinue
    Invoke-Native cmake (Get-ConfigureOptions $Options)
}
# What a configure reads that the build rules of a kept build directory do not watch (build.ninja runs CMake again for a
# changed CMake file): the options, the commit and the tags (the build identity, cmake/update_config.cmake), the file
# list (the file(GLOB) results: no glob has CONFIGURE_DEPENDS, so Ninja runs no glob check), the presets and the
# environment. $null when git cannot answer.
function Get-ConfigureKey([string[]]$Options) {
    $parts = [Collections.Generic.List[string]]::new()
    $parts.AddRange([string[]](Get-ConfigureOptions $Options))
    foreach ($arguments in @(@('rev-parse', 'HEAD'), @('for-each-ref', '--format=%(objectname) %(refname)', 'refs/tags'),
            @('ls-files', '--cached', '--others', '--deleted', '--exclude-standard'))) {
        $output = @(& git -C $repository @arguments)
        if ($LASTEXITCODE) { return $null }
        $parts.AddRange([string[]]$output)
    }
    $parts.Add([IO.File]::ReadAllText("$repository\CMakePresets.json"))
    foreach ($variable in Get-ChildItem Env: | Where-Object { $_.Name -like 'MAICORD_*' -or $_.Name -eq 'PATH' } | Sort-Object Name) {
        $parts.Add("$($variable.Name)=$($variable.Value)")
    }
    $hash = [Security.Cryptography.SHA256]::Create()
    try { [BitConverter]::ToString($hash.ComputeHash([Text.Encoding]::UTF8.GetBytes($parts -join "`n"))) } finally { $hash.Dispose() }
}
# The Ninja that the cache names. The build starts it directly: cmake --build only starts the same Ninja.
function Get-Ninja { [regex]::Match([IO.File]::ReadAllText($cache), '(?m)^CMAKE_MAKE_PROGRAM:[A-Z]+=(.+?)\r?$').Groups[1].Value }
function Invoke-Build([string[]]$Targets) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Invoke-Native (Get-Ninja) (@('-C', $build, '-j', $jobs) + $Targets)
    Write-Host ('Build: {0:F2} seconds ({1} workers).' -f $timer.Elapsed.TotalSeconds, $jobs)
    # The client audits itself when it links (tools/audit_image.py, cmake/client.cmake).
    if ($Targets -contains 'MaiCord') { Write-Host "Client image: MaiCord.exe bytes=$((Get-Item -LiteralPath $client).Length)" }
}
function Get-Regex([string[]]$Values) { '^(' + (($Values | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')$' }

try {
    # Runs on this build directory wait for each other. Runs on the build directory of another checkout do not.
    try {
        if (!($locked = $mutex.WaitOne(0))) {
            Write-Host 'Waiting for another MaiCord Release build or test invocation...'
            $locked = $mutex.WaitOne([TimeSpan]::FromMinutes(45))
        }
    } catch [Threading.AbandonedMutexException] { $locked = $true }
    if (!$locked) { throw 'Another MaiCord Release build or test invocation is still active after 45 minutes.' }
    if (!$SkipClient) {
        foreach ($running in Get-Process -Name MaiCord -ErrorAction SilentlyContinue) {
            if (!$running.Path) { throw 'Cannot determine the running MaiCord path before linking.' }
            if ([IO.Path]::GetFullPath($running.Path) -eq $client) { throw "Close MaiCord before rebuilding $client." }
        }
    }
    # Ninja's default worker count, capped at one per free GiB of commit past the first.
    $freeCommit = [long](Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory * 1KB
    $jobs = [string][Math]::Max(1, [Math]::Min([Math]::Min(32, [Environment]::ProcessorCount + 2), [Math]::Floor($freeCommit / 1GB) - 1))

    # CMake fixes the compiler in its cache: another toolchain starts from a fresh cache.
    $compiler = "$llvm\clang-cl.exe"
    $cache = Join-Path $build 'CMakeCache.txt'
    if (Test-Path -LiteralPath $cache) {
        $cached = [regex]::Match([IO.File]::ReadAllText($cache), '(?m)^CMAKE_CXX_COMPILER:[A-Z]+=(.+?)\r?$')
        if (!$cached.Success -or [IO.Path]::GetFullPath($cached.Groups[1].Value) -ne [IO.Path]::GetFullPath($compiler)) {
            Write-Host "Reconfiguring $build for $compiler."
            Remove-Item -LiteralPath $cache
            Remove-Item -LiteralPath (Join-Path $build 'CMakeFiles') -Recurse -Force -ErrorAction SilentlyContinue
        }
    }

    # The source rules (tools/check_source_rules.py: shader twins, constant buffers, ...) run with the client's link, or alone.
    $linkClient = !$SkipClient
    if ($Test -or $PerfProbe -or $StartupProbe) {
        # A private LOCALAPPDATA/TEMP for the run, owned by this repository. A profile that an interrupted run left goes first.
        $testProfile = Join-Path $build 'test-profile'
        $marker = Join-Path $testProfile '.maicord-test-profile'
        if (Test-Path -LiteralPath $testProfile) {
            if (!(Test-Path -LiteralPath $marker -PathType Leaf) -or [IO.File]::ReadAllText($marker).Trim() -ne $repository) {
                throw "$testProfile belongs to another checkout."
            }
            Remove-Item -LiteralPath $testProfile -Recurse -Force
        }
        [void](New-Item -ItemType Directory -Path "$testProfile\Temp")
        [IO.File]::WriteAllText($marker, $repository)
    }
    $on = { param($value) if ($value) { 'ON' } else { 'OFF' } }
    # The perf probe's sampler and allocation sites walk stacks through unwind tables.
    $options = @("-DMAICORD_BUILD_TESTS=$(& $on $Test)", "-DMAICORD_BUILD_PERF_PROBE=$(& $on $PerfProbe)",
        "-DMAICORD_CLIENT_TEST_HOOKS=$(& $on $TestHooks)",
        "-DMAICORD_UNWIND_TABLES=$(& $on $PerfProbe)",
        "-DMAICORD_SIZE_REPORT=$(& $on $SizeReport)",
        "-DMAICORD_STARTUP_PROBE=$(& $on $StartupProbe)", "-DMAICORD_TEST_AUDIO_PLAYBACK=$(& $on $AudioPlaybackProbe)",
        "-DMAICORD_TEST_PREBUILT_CLIENT=$(& $on $SkipClient)", "-DMAICORD_TEST_TIMEOUT_SCALE=$TestTimeoutScale",
        "-DMAICORD_TESTS_AFTER_CLIENT=$(& $on (!$TestNames -and !$TestShard))",
        "-DMAICORD_TEST_PROFILE_DIRECTORY=$(if ($Test) { $testProfile })")
    # A kept build directory configures again only when the key of the last configure changed (Get-ConfigureKey). The
    # build runs CMake again for a changed CMake file. A test run first has Ninja build build.ninja alone, because it
    # reads the test list before the build.
    $key = if ($KeepIntermediates) { Get-ConfigureKey $options }
    if ($key -and (Test-Path -LiteralPath $cache) -and (Test-Path -LiteralPath (Join-Path $build 'build.ninja')) -and
            (Test-Path -LiteralPath $configureKey) -and [IO.File]::ReadAllText($configureKey) -eq $key) {
        Write-Host 'Configure skipped: no option, commit, tag, file name, preset or environment changed since the last one.'
        if ($Test) { Invoke-Native (Get-Ninja) @('-C', $build, 'build.ninja') }
    } else {
        Invoke-Configure $options
        if ($key) { [IO.File]::WriteAllText($configureKey, $key) }
    }
    $restoreClient = $StartupProbe.IsPresent

    $targets = @()
    if ($Test) {
        # Opt-in labels run only when -TestNames names their tests (showcase: website screenshots).
        $skippedLabels = @($ExcludeTestLabels) + @(if (!$TestNames) { 'showcase' })
        # Each line: name, CI shard, labels, executable target and "client" for a test that uses the client. The line
        # number is the test's directory in the profile (cmake/tests.cmake).
        $index = 0
        $catalog = foreach ($line in [IO.File]::ReadAllLines("$build\maicord-tests.txt")) {
            $name, $shard, $labels, $target, $uses = $line.Split("`t")
            [pscustomobject]@{ Name = $name; Shard = $shard; Labels = @($labels.Split(';') | Where-Object { $_ }); Target = $target
                Client = $uses -ceq 'client'; Index = ++$index }
        }
        foreach ($name in $TestNames) { if ($catalog.Name -cnotcontains $name) { throw "Unknown registered test: $name" } }
        $selected = @($catalog | Where-Object {
            (!$TestNames -or $TestNames -ccontains $_.Name) -and (!$TestShard -or $TestShard -ccontains $_.Shard)
        })
        if ($TestShard -and !$selected) { throw "Test shard $($TestShard -join ', ') selects no tests." }
        foreach ($entry in $selected) {
            [void][IO.Directory]::CreateDirectory("$testProfile\$($entry.Index)\Temp")
            [void][IO.Directory]::CreateDirectory("$testProfile\$($entry.Index)\Local")
        }
        # Tests carrying a skipped label never run, so their executables are not built.
        $run = @($selected | Where-Object { !($_.Labels | Where-Object { $skippedLabels -ccontains $_ }) })
        $targets += @($run | Where-Object Target | ForEach-Object Target | Sort-Object -Unique)
        if ($linkClient -and $TestNames -and !$SizeReport -and !($run | Where-Object Client)) {
            $linkClient = $false
            Write-Host 'MaiCord.exe not linked or audited: no named test uses the client. A run without -TestNames links it.'
        }
    }
    $targets = @(if ($linkClient) { 'MaiCord' } else { 'maicord_source_rules' }) + $targets
    if ($PerfProbe) { $targets += 'MaiCordPerfProbe' }
    Invoke-Build $targets
    if ($SizeReport -and !$SkipClient) {
        Invoke-Native python @("$PSScriptRoot\report_binary_size.py", $client)
    }

    if ($StartupProbe) {
        & "$PSScriptRoot\perf\run_perf.ps1" -ProductionStartup -Execute -Probe $client -ProfileRoot $testProfile @PerfArguments
    }
    if ($PerfProbe) {
        & "$PSScriptRoot\perf\run_perf.ps1" -Execute -Probe "$release\MaiCordPerfProbe.exe" -ProfileRoot $testProfile @PerfArguments
    }
    if ($Test) {
        if ($ClientWaitSeconds) {
            $wait = [Diagnostics.Stopwatch]::StartNew()
            while (!(Test-Path -LiteralPath $client -PathType Leaf)) {
                if ($wait.Elapsed.TotalSeconds -ge $ClientWaitSeconds) { throw "No MaiCord.exe in $release after $ClientWaitSeconds seconds." }
                Start-Sleep -Seconds 1
            }
        }
        $arguments = @('--test-dir', $build, '--output-on-failure', '--parallel', [Math]::Max(1, [Math]::Min(16, [Environment]::ProcessorCount)))
        if ($VerbosePreference -eq 'Continue') { $arguments += '--verbose' }
        if ($skippedLabels) { $arguments += '--label-exclude', (Get-Regex $skippedLabels) }
        if ($TestNames -or $TestShard) { $arguments += '--tests-regex', (Get-Regex $selected.Name) }
        # Each app-line test process appends "<checked> <skipped>" reference groups (tests/ui/text/app_line_reference.hpp).
        $textReference = "$testProfile\text-reference.txt"
        $environment = @{ LOCALAPPDATA = $testProfile; TEMP = "$testProfile\Temp"; TMP = "$testProfile\Temp"; MAICORD_UI_PROBE_CAPTURE_DIR = $null
            MAICORD_TEXT_REFERENCE_SUMMARY = $textReference }
        if ($ProbeCaptureDirectory) {
            $environment.MAICORD_UI_PROBE_CAPTURE_DIR = (New-Item -ItemType Directory -Force -Path $ProbeCaptureDirectory).FullName
        }
        $previous = @{}
        foreach ($name in $environment.Keys) {
            $previous[$name] = [Environment]::GetEnvironmentVariable($name)
            [Environment]::SetEnvironmentVariable($name, $environment[$name])
        }
        # One test run at a time on the machine: the tests share the GPU chains (RESOURCE_LOCK native_gpu), the audio
        # endpoint, the input focus and the clipboard. A run on another build directory waits here, not for the build.
        $testMutex = [Threading.Mutex]::new($false, 'Local\MaiCordTestRun')
        $testLocked = $false
        try {
            try {
                if (!($testLocked = $testMutex.WaitOne(0))) {
                    Write-Host 'Waiting for the MaiCord test run of another build directory...'
                    $testLocked = $testMutex.WaitOne([TimeSpan]::FromMinutes(45))
                }
            } catch [Threading.AbandonedMutexException] { $testLocked = $true }
            if (!$testLocked) { throw 'Another MaiCord test run is still active after 45 minutes.' }
            # CTest stops every test at the deadline; the elapsed check below enforces it exactly.
            $arguments += '--stop-time', (Get-Date).AddSeconds($TestDeadlineSeconds + 1).ToString('HH:mm:ss', [Globalization.CultureInfo]::InvariantCulture)
            $timer = [Diagnostics.Stopwatch]::StartNew()
            & ctest @arguments
            $failed = $LASTEXITCODE
            $seconds = $timer.Elapsed.TotalSeconds
        } finally {
            if ($testLocked) { $testMutex.ReleaseMutex() }
            $testMutex.Dispose()
            foreach ($name in $previous.Keys) { [Environment]::SetEnvironmentVariable($name, $previous[$name]) }
        }
        if (Test-Path -LiteralPath $textReference) {
            # Groups that used a system font this machine has another version of are skipped, not failed: show the loss.
            $runs = @(Get-Content -LiteralPath $textReference | ForEach-Object { , [long[]]($_ -split ' ') })
            $checked = ($runs | ForEach-Object { $_[0] } | Measure-Object -Sum).Sum
            $skipped = ($runs | ForEach-Object { $_[1] } | Measure-Object -Sum).Sum
            $whole = @($runs | Where-Object { $_[0] -eq 0 -and $_[1] -gt 0 }).Count
            $message = "Text references: $whole of $($runs.Count) app-line tests skipped entirely; $checked of $($checked + $skipped) case groups checked."
            if ($skipped) { $message += ' This machine has system fonts the references were not recorded with.' }
            Write-Host $message
            if ($skipped -and $env:GITHUB_ACTIONS) { Write-Host "::warning::$message" }
        }
        if ($AudioPlaybackProbe) {
            # The playback probe's report, which passing tests do not print.
            $log = [IO.File]::ReadAllText("$build\Testing\Temporary\LastTest.log")
            $match = [regex]::Match($log, '(?ms)^\d+/\d+ Testing: maicord_account_audio_playback\r?\n.*?^Output:\r?\n-+\r?\n(.*?)^<end of output>')
            if ($match.Success) { Write-Host $match.Groups[1].Value.TrimEnd() }
        }
        if ($seconds -gt $TestDeadlineSeconds) { throw ('The test suite exceeded {0} seconds ({1:F2} seconds).' -f $TestDeadlineSeconds, $seconds) }
        if ($failed) { throw "The test suite failed ($failed)." }
        Write-Host ('Tests passed in {0:F2} seconds.' -f $seconds)
    }
} catch {
    $primary = $_
    throw
} finally {
    # Never leave the startup-measuring candidate as the normal client, nor
    # anything but the client, its runtime assets and the CMake cache in the build directory
    # (without the CMake ownership manifest, after a failed configure, the
    # temporary profiles). Windows Error Reporting writes crashed test
    # executables' dumps under the real profile; MaiCord.exe dumps are kept.
    $late = $null
    foreach ($step in {
        if ($restoreClient) { Invoke-Configure @('-DMAICORD_STARTUP_PROBE=OFF'); Invoke-Build @('MaiCord') }
    }, {
        if ($locked -and $KeepIntermediates) { if ($testProfile) { Remove-Item -LiteralPath $testProfile -Recurse -Force -ErrorAction SilentlyContinue } }
        elseif ($locked) {
            & "$PSScriptRoot\maintain_build_outputs.ps1" -Apply -RuntimeOnly:(Test-Path -LiteralPath "$build\maicord-build-outputs.txt")
            # Generated sources and test packages are rebuilt by every run that needs them; none is a runtime asset.
            if (Test-Path -LiteralPath "$build\generated") { Remove-Item -LiteralPath "$build\generated" -Recurse -Force }
        }
    }, {
        if ($locked -and $Test) {
            Get-ChildItem -LiteralPath "$([Environment]::GetFolderPath('LocalApplicationData'))\CrashDumps" -Filter 'MaiCord?*.exe.*.dmp' -File -ErrorAction SilentlyContinue |
                Remove-Item -Force -ErrorAction SilentlyContinue
        }
    }) {
        try { & $step } catch { if ($primary -or $late) { Write-Warning "Finalization failed: $_" } else { $late = $_ } }
    }
    if ($locked) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
    if ($late) { throw $late }
}
