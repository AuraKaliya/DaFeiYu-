param([string]$App,[string]$Root)
$ErrorActionPreference = 'Stop'
$folder = Join-Path $Root ([guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($folder)
$utf8 = [Text.UTF8Encoding]::new($false)

# 写入本次专用日志段，保持末尾半行可控。
function Write-Segment([string]$name,[string[]]$rows,[string]$tail='') {
    [IO.File]::WriteAllText((Join-Path $folder $name),($rows -join "`n")+"`n"+$tail,$utf8)
}
# 调用正式只读入口，核对退出后按 JSONL 解析每一行。
function Read-Query([string[]]$filters,[int]$code=0) {
    $rows = & $App --log-query $folder @filters
    if ($LASTEXITCODE -ne $code) { throw "query exit $LASTEXITCODE, expected $code" }
    $rows | ForEach-Object { ConvertFrom-Json -InputObject $_ }
}
$old='{"schema":1,"event":"process.started","utcMs":1000,"seq":1,"level":"info","component":"host"}'
$action='{"schema":1,"event":"action.accepted","utcMs":1500,"seq":2,"level":"info","type":"plugin.mc.companion","content":{"arguments":{"distance":3}},"definition":{"fields":{"arguments":{"distance":"integer"}}},"droppedBefore":2}'
Write-Segment 'software-1-7-1-1.jsonl' @($old,$action)
Write-Segment 'software-1-7-1-3.jsonl' @('{"schema":99,"event":"future","seq":8}') '{"schema":'
Write-Segment 'software-2-8-1-1.jsonl' @($old)
$rows = @(Read-Query @('--type','plugin.mc.companion','--field','content.arguments.distance=3','--from','1970-01-01T08:00:01.500+08:00','--to','1970-01-01T00:00:02Z'))
$stats = $rows[-1]
if ($rows.Count -ne 2 -or $rows[0].line -ne 2 -or !(Test-Path -LiteralPath $rows[0].file) -or
    $stats.matched -ne 1 -or $stats.files.Count -ne 3 -or $stats.files[0].dropped -ne 2 -or
    $stats.files[1].missingSegmentsBefore -ne 1 -or !$stats.files[1].partialTail) { throw 'field, time or coverage mismatch' }
if (@(Read-Query @('--type','software','--level','info'))[-1].matched -ne 2) { throw 'legacy rows lost' }
if (@(Read-Query @('--event','future'))[-1].matched -ne 1) { throw 'unknown schema lost' }
if (@(Read-Query @('--event','action.accepted','--to','1970-01-01T00:00:01.500Z'))[-1].matched -ne 0) { throw 'upper bound is exclusive' }
Write-Segment 'software-3-9-1-1.jsonl' @($old,'{bad}')
$bad = @(Read-Query @() 1)[-1]
if ($bad.ok -or $bad.files[-1].errorLine -ne 2 -or $bad.files[-1].rows -ne 1) { throw 'invalid record was not located' }
