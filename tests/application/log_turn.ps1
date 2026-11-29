param([string]$App,[string]$Root)
$ErrorActionPreference = 'Stop'
$folder = Join-Path $Root ([guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($folder)
$utf8 = [Text.UTF8Encoding]::new($false)
$log = Join-Path $folder 'software.jsonl'
$trace = Join-Path $folder 'events.jsonl'
$base = '{"schema":1,"seq":1,"utcMs":15,"event":"action.accepted","level":"info","instance":"A","session":57,"turn":6,"step":2,"attempt":1,"invocation":8,"work":"w","pluginInstance":22}'
[IO.File]::WriteAllText($log, $base+"`n"+$base.Replace('"A"','"B"')+"`n", $utf8)
$lines = @(
    '{"schema":1,"seq":1,"kind":"trace.open","instance":"A"}',
    '{"schema":1,"seq":2,"kind":"model.exited","session":57,"run":6,"step":2,"attempt":1,"submittedNs":10,"startedNs":20}',
    '{"schema":1,"seq":3,"kind":"tool.candidate","session":57,"run":6,"step":2,"attempt":1,"candidate":5,"invocation":0}',
    '{"schema":1,"seq":4,"kind":"tool.candidate","session":57,"run":6,"step":2,"attempt":1,"candidate":7,"invocation":0}',
    '{"schema":1,"seq":5,"kind":"tool.admitted","session":57,"run":6,"step":2,"attempt":1,"candidate":5,"invocation":8,"accepted":true,"timeNs":30}',
    '{"schema":1,"seq":6,"kind":"tool.exited","session":57,"run":6,"step":2,"attempt":1,"candidate":5,"invocation":8,"timeNs":83}',
    '{"schema":1,"seq":7,"kind":"mail.received","instance":22,"body":{"work":"w"}}',
    '{"schema":1,"seq":8,"kind":"mail.received","instance":23,"body":{"work":"w"}}',
    '{"schema":1,"seq":9,"kind":"run.exited","session":57,"run":6}',
    '{"schema":1,"seq":10,"kind":"trace.closed"}')
# 用同一证据包调用正式 CLI，按约定检查成功或缺少可靠关联。
function Read-Turn([string[]]$extra,[int]$code=0) {
    $rows = & $App --log-turn $log --instance A --session 57 --turn 6 @extra
    if ($LASTEXITCODE -ne $code) { throw "log-turn exit $LASTEXITCODE, expected $code" }
    $rows | ForEach-Object { ConvertFrom-Json -InputObject $_ }
}
[IO.File]::WriteAllText($trace, ($lines -join "`n")+"`n", $utf8)
$one = @(Read-Turn @('--trace',$trace,'--work','w'))
if (($one.line -join ',').TrimEnd(',') -ne '1,2,3,5,6,7' -or $one[-1].traceStatus -ne 'closed' -or
    $one[1].timing.queue.duration -ne 10 -or $null -ne $one[1].timing.duration -or
    $one[4].timing.duration -ne 53 -or $one[-1].softwareMatched -ne 1) { throw 'scope, candidate, timing or receipt mismatch' }
$none = @(Read-Turn @())
if ($none[-1].traceStatus -ne 'notProvided' -or $none[-1].softwareMatched -ne 1) { throw 'missing trace hid original software record' }
[IO.File]::WriteAllText($trace, ($lines[0..4] -join "`n")+"`n"+'{"seq":', $utf8)
if (@(Read-Turn @('--trace',$trace))[-1].traceStatus -ne 'incomplete') { throw 'truncated trace hidden' }
# 字段类型错误和 JSON 断裂都应定位到坏行，且保留此前已读记录。
foreach ($badLine in @($lines[4].Replace('"accepted":true','"accepted":"wrong"'), '{"invalid":')) {
    [IO.File]::WriteAllText($trace, (($lines[0..3] + $badLine) -join "`n")+"`n", $utf8)
    $result = @(Read-Turn @('--trace',$trace) 1)
    if ($result[-1].traceErrorLine -ne 5 -or $result[-1].traceMatched -ne 3) { throw 'invalid Trace record location or prefix' }
}
foreach ($item in @(@('{"schema":1,"seq":1,"kind":"trace.open","instance":"B"}','differentInstance'),@('{"schema":1,"seq":1,"kind":"trace.open"}','unlinked'))) {
    [IO.File]::WriteAllText($trace, $item[0]+"`n", $utf8)
    $result = @(Read-Turn @('--trace',$trace) 1)
    if ($result[-1].traceStatus -ne $item[1] -or $result[-1].traceMatched -ne 0) { throw 'unverified instance joined' }
}
