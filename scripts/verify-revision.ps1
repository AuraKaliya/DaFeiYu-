# 从给定提交单独检出源码，执行项目预设的全量离线测试并留下可核对的证据。
# 步骤：固定 Git 对象 → 在新目录配置与构建 → 对照登记清单和 JUnit → 保存分阶段结果。
param(
    [string]$Revision = 'HEAD',
    [ValidateSet('Debug','Release')][string]$Configuration = 'Release',
    [ValidateSet('windows-ui','windows-tests')][string]$Preset = 'windows-ui',
    [string]$OutputRoot,
    [ValidateRange(1,2147483647)][int]$BuildJobs = 4,
    [ValidateRange(1,2147483647)][int]$TestJobs = 1,
    [ValidatePattern('^-D[A-Za-z_][A-Za-z0-9_.-]*(?::[A-Za-z_]+)?=')][string[]]$ConfigureArgument = @()
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$commit = & git -C $repo rev-parse --verify --end-of-options "${Revision}^{commit}"
if ($LASTEXITCODE -ne 0 -or $commit -notmatch '^(?:[0-9a-f]{40}|[0-9a-f]{64})$') { throw "无法定位提交 $Revision" }
if (!$OutputRoot) { $OutputRoot = Join-Path $repo 'build/revision-check' }
$OutputRoot = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputRoot)
$stamp = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$unique = [Guid]::NewGuid().ToString('N').Substring(0,8)
$run = [IO.Directory]::CreateDirectory((Join-Path $OutputRoot "$stamp-$($commit.Substring(0,8))-$unique")).FullName
$source = Join-Path $run 'source'
$build = Join-Path $run 'build'
$temp = [IO.Directory]::CreateDirectory((Join-Path $run 'temp')).FullName
$summary = [ordered]@{
    revision=$commit; preset=$Preset; configuration=$Configuration; buildJobs=$BuildJobs; testJobs=$TestJobs
    started=[DateTimeOffset]::Now.ToString('o'); finished=$null; state='running'; stages=[ordered]@{}
    registered=$null; reported=$null; passed=$null; failed=$null; skipped=$null
    missingTests=@(); unexpectedTests=@()
}

# 保存本阶段的起止时间与真实退出码，失败时在同一目录保留完整输出。
function Invoke-CheckStage([string]$Name,[string]$Command,[string[]]$Arguments,[string]$Log) {
    $item = [ordered]@{ started=[DateTimeOffset]::Now.ToString('o'); finished=$null; exitCode=$null; log=$Log }
    $summary.stages[$Name] = $item
    Write-Output "[$Name] $run"
    try {
        $program = (Get-Command $Command -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
        # Windows PowerShell 将原生 stderr 转成错误流；Git 进度及 CMake 警告由进程退出码判定。
        $previousPreference = $ErrorActionPreference
        try {
            $ErrorActionPreference = 'Continue'
            & $program @Arguments > (Join-Path $run $Log) 2> (Join-Path $run "$Name.stderr.log")
            $item.exitCode = $LASTEXITCODE
        } finally { $ErrorActionPreference = $previousPreference }
        if ($item.exitCode -ne 0) { throw "$Name 退出码 $($item.exitCode)，见 $run" }
    } finally { $item.finished = [DateTimeOffset]::Now.ToString('o') }
}

$oldTemp,$oldTmp,$oldCache = $env:TEMP,$env:TMP,$env:npm_config_cache
Push-Location -LiteralPath $repo
try {
    $env:TEMP = $temp
    $env:TMP = $temp
    if (!$oldCache) { $env:npm_config_cache = Join-Path $run 'npm-cache' }
    Invoke-CheckStage 'clone' 'git' @('clone','--local','--no-checkout','--no-tags','--',$repo,$source) 'clone.log'
    Invoke-CheckStage 'checkout' 'git' @('-C',$source,'checkout','--detach',$commit) 'checkout.log'
    Set-Location -LiteralPath $source
    $actual = & git rev-parse HEAD
    if ($LASTEXITCODE -ne 0 -or $actual -ne $commit) { throw '隔离副本与冻结提交不符' }

    Invoke-CheckStage 'configure' 'cmake' (@('--preset',$Preset,'-B',$build)+$ConfigureArgument) 'configure.log'
    Invoke-CheckStage 'build' 'cmake' @('--build',$build,'--config',$Configuration,'--parallel',$BuildJobs) 'build.log'
    $suite = @('--test-dir',$build,'-C',$Configuration)
    Invoke-CheckStage 'register' 'ctest' ($suite+'--show-only=json-v1') 'registered.json'
    $registered = (Get-Content -Raw -LiteralPath (Join-Path $run 'registered.json') | ConvertFrom-Json).tests
    $summary.registered = @($registered).Count
    $junit = Join-Path $run 'tests.xml'
    try {
        Invoke-CheckStage 'test' 'ctest' ($suite+@('--no-tests=error','--output-on-failure','-j',$TestJobs,'--output-junit',$junit)) 'ctest.log'
    } finally {
        if (Test-Path -LiteralPath $junit -PathType Leaf) {
            [xml]$xml = Get-Content -Raw -Encoding UTF8 -LiteralPath $junit
            $cases = $xml.SelectNodes('//testcase')
            $summary.reported = $cases.Count
            $summary.failed = $xml.SelectNodes('//testcase[failure or error]').Count
            $summary.skipped = $xml.SelectNodes('//testcase[skipped]').Count
            $summary.passed = $summary.reported - $summary.failed - $summary.skipped
            $expectedNames = @($registered | ForEach-Object { $_.name })
            $actualNames = @($cases | ForEach-Object { $_.GetAttribute('name') })
            $difference = @(Compare-Object -ReferenceObject $expectedNames -DifferenceObject $actualNames -CaseSensitive)
            $summary.missingTests = @($difference | Where-Object SideIndicator -eq '<=' | ForEach-Object InputObject)
            $summary.unexpectedTests = @($difference | Where-Object SideIndicator -eq '=>' | ForEach-Object InputObject)
        }
    }
    if (!$summary.registered -or $summary.registered -ne $summary.reported -or $summary.failed -or
        $summary.missingTests.Count -or $summary.unexpectedTests.Count) {
        throw "测试清单与回执不符或有失败，见 $run"
    }
    $summary.state = if ($summary.skipped) { 'passed_with_skips' } else { 'passed' }
} catch {
    $summary.state = 'failed'
    $summary.error = $_.Exception.Message
    throw
} finally {
    $env:TEMP,$env:TMP,$env:npm_config_cache = $oldTemp,$oldTmp,$oldCache
    Pop-Location
    $summary.finished = [DateTimeOffset]::Now.ToString('o')
    $summary | ConvertTo-Json -Depth 6 | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $run 'summary.json')
    Write-Output "审查记录 $run"
}
