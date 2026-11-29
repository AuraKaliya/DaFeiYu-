param([string]$Cli,[string]$Fixture,[string]$Root,[string]$Evidence)
$ErrorActionPreference='Stop'
$base=[IO.Path]::GetFullPath($Root)
$folder=Join-Path $base ([guid]::NewGuid().ToString('N'))
$null=New-Item -ItemType Directory -Force -Path $folder

# 每个阶段独立启动进程，固定模型调用数和持久渠道行数由夹具核对。
function Invoke-Phase([string]$Phase,[string]$Data) {
    & $Fixture $Phase $Data
    if ($LASTEXITCODE -ne 0) { throw "Fixture failed at $Phase" }
}
# 正式 CLI 从原提交、投递号或档案初始化事件查询，确认覆盖完整后返回原行。
# 步骤：核对 Trace 已关闭 → 运行原号查询 → 检查源文件与覆盖摘要。
function Read-Facts([string]$Data,[string[]]$Filters) {
    if (Test-Path -LiteralPath (Join-Path $Data 'trace/events.jsonl')) { throw 'Trace must be off' }
    $lines=@(& $Cli --log-query (Join-Path $Data 'logs') --type chat.main @Filters | ForEach-Object { $_ | ConvertFrom-Json })
    $summary=$lines[-1]
    if ($LASTEXITCODE -ne 0 -or !$summary.ok -or @($summary.files | Where-Object { $_.dropped -or $_.partialTail -or $_.missingSegmentsBefore }).Count) {
        throw 'Incomplete software log coverage'
    }
    foreach ($line in $lines | Where-Object kind -eq record) {
        if (!$line.line -or !(Test-Path -LiteralPath $line.file)) { throw 'Lost physical source' }
        $line.record
    }
}
# 按事件和可选操作取唯一原行，重复或缺失都使验收失败。
function Get-One($Rows,[string]$Event,[string]$Operation) {
    $matches=@($Rows | Where-Object { $_.event -eq $Event -and (!$Operation -or $_.content.operation -eq $Operation) })
    if ($matches.Count -ne 1) { throw "Expected one $Event $Operation, got $($matches.Count)" }
    return $matches[0]
}
# 逐项核对首次故障、同号补写和独立的渠道实写，再用原投递号反查。
# 步骤：按提交号查起止事件 → 核对原件与实写 → 按投递号回查同一次提交。
function Check-Repair([string]$Data,[string]$Submission,[string]$Operation,[string]$State,[string]$Reason) {
    $facts=@(Read-Facts $Data @('--field',"content.submission=$Submission"))
    $pending=Get-One $facts 'storage.pending' $Operation
    $repair=Get-One $facts 'storage.repaired' $Operation
    $commit=Get-One $facts 'reply.committed'
    $entered=Get-One @($facts | Where-Object {$_.content.state -eq 'accepted'}) 'input.admission'
    if ($pending.level -ne 'warn' -or $pending.content.reason -ne $Reason -or !$pending.content.sqliteCode -or
        !$pending.instance -or $repair.instance -ne $pending.instance -or $repair.level -ne 'info' -or $repair.seq -le $pending.seq -or $repair.content.state -ne $State -or
        !$pending.content.conversation -or $repair.content.conversation -ne $pending.content.conversation -or
        $pending.content.message -ne $entered.content.message -or $repair.content.message -ne $commit.content.message) { throw "Wrong repair for $Operation" }
    if ($Operation -eq 'reply') {
        $delivery=@(Read-Facts $Data @('--field',("content.delivery="+$pending.content.delivery)))
        $byKey=Get-One $delivery 'storage.repaired' 'reply'
        if ($byKey.content.channelMessage -ne $commit.content.channelMessage -or $byKey.content.submission -ne $Submission -or
            $pending.content.PSObject.Properties['channelMessage']) {throw 'Early or mismatched channel confirmation'}
    }
    Write-Output "$Submission $Operation $Reason -> $State, input=$($repair.content.message) turn=$($entered.turn) channel=$($commit.content.channelMessage)"
}
try {
    $writes=Join-Path $folder 'writes'
    Invoke-Phase 'writes' $writes
    Check-Repair $writes 'locked' 'dispatch' 'dispatching' 'busy'
    Check-Repair $writes 'out' 'reply' 'delivered' 'busy'
    $insert=@(Read-Facts $writes @('--field','content.source=terminal','--field','content.submission=before-store'))
    $failed=Get-One $insert 'storage.failed' 'insert'
    $stored=Get-One $insert 'input.stored'
    $sent=Get-One $insert 'reply.committed'
    if ($failed.level -ne 'error' -or $failed.content.reason -ne 'busy' -or $failed.content.PSObject.Properties['message'] -or
        $failed.seq -ge $stored.seq -or $sent.content.message -ne $stored.content.message) {throw 'Failed insert acquired a new input prematurely'}
    $migration=Get-One @(Read-Facts $writes @('--event','database.migrated')) 'database.migrated'
    if ($migration.content.fromVersion -ne 1 -or $migration.content.toVersion -le 1 -or !$migration.content.conversation) {throw 'Missing committed migration'}
    $receipts=Join-Path $folder 'receipts'
    Invoke-Phase 'receipt' $receipts
    Check-Repair $receipts 'receipt-1' 'receipt' 'accepted' 'constraint'

    $restart=Join-Path $folder 'restart'
    foreach ($phase in 'before','after','again') { Invoke-Phase $phase $restart }
    $queued=@(Read-Facts $restart @('--field','content.submission=queue-2'))
    $restored=Get-One $queued 'recovery.resolved'
    $old=Get-One @($queued | Where-Object {$_.content.state -eq 'queued' -and !$_.content.paused}) 'input.admission'
    $entered=Get-One @($queued | Where-Object {$_.content.state -eq 'accepted'}) 'input.admission'
    $commit=Get-One $queued 'reply.committed'
    if ($restored.content.fromState -ne 'queued' -or $restored.content.disposition -ne 'paused' -or
        !$old.instance -or !$restored.instance -or $restored.content.priorInstance -ne $old.instance -or $restored.instance -eq $old.instance -or $entered.instance -ne $restored.instance -or
        $old.content.message -ne $commit.content.message -or $restored.content.conversation -ne $old.content.conversation -or
        $commit.turn -ne $entered.turn -or !$commit.content.channelMessage) { throw 'Queue recovery did not resolve original input and reply' }
    $uncertain=@(Read-Facts $restart @('--field','content.submission=in-flight'))
    $unknown=Get-One $uncertain 'recovery.unconfirmed'
    $prior=Get-One @($uncertain | Where-Object {$_.content.state -eq 'accepted'}) 'input.admission'
    $reply=Get-One $uncertain 'reply.committed'
    if ($unknown.level -ne 'warn' -or $unknown.content.fromState -ne 'dispatching' -or $unknown.content.disposition -ne 'unknown' -or
        $unknown.content.priorInstance -ne $old.instance -or $unknown.instance -ne $restored.instance -or $prior.instance -ne $old.instance -or
        $reply.instance -ne $old.instance -or $reply.content.message -ne $unknown.content.message -or !$reply.content.channelMessage -or
        @($uncertain | Where-Object event -eq 'storage.repaired').Count) { throw 'Uncertain input was replayed or reported repaired' }
    Write-Output "queue-2 queued -> paused -> admitted once, channel=$($commit.content.channelMessage); in-flight dispatching -> unknown, one original reply=$($reply.content.channelMessage)"

    $lost=Join-Path $folder 'pending-restart'
    foreach ($phase in 'before-pending','after-pending','again-pending') { Invoke-Phase $phase $lost }
    $lostInput=@(Read-Facts $lost @('--field','content.submission=in-flight'))
    $unclear=Get-One $lostInput 'recovery.unconfirmed'
    $waiting=Get-One $lostInput 'reply.pending'
    $byDelivery=@(Read-Facts $lost @('--field',("content.delivery="+$waiting.content.delivery)))
    $responsibility=Get-One $byDelivery 'storage.pending' 'reply'
    $lostTurn=Get-One @($lostInput | Where-Object {$_.content.state -eq 'accepted'}) 'input.admission'
    if ($lostTurn.instance -ne $waiting.instance -or $unclear.content.priorInstance -ne $waiting.instance -or $unclear.content.message -ne $responsibility.content.message -or
        @($byDelivery | Where-Object {$_.event -in @('reply.committed','storage.repaired')}).Count) {
        throw 'Uncommitted reply was reported recovered across restart'
    }
    Write-Output "pending reply $($waiting.content.delivery): original input unknown on restart, verified channel writes=0"

    $broken=Join-Path $folder 'broken'
    Invoke-Phase 'database' $broken
    foreach ($phase in 'open','migration') {
        $row=Get-One @(Read-Facts (Join-Path $broken $phase) @('--event','database.failed')) 'database.failed' $phase
        if ($row.level -ne 'error' -or !$row.content.sqliteCode -or !$row.content.reason -or
            ($phase -eq 'migration' -and $row.content.fromVersion -ne 1)) {throw 'Missing initialization failure category'}
    }
    if ($Evidence) {
        foreach ($case in 'writes','receipts','restart','pending-restart','broken/open','broken/migration') {
            $destination=Join-Path $Evidence "$case/logs"
            $null=New-Item -ItemType Directory -Force -Path $destination
            Get-ChildItem -LiteralPath (Join-Path $folder "$case/logs") -File -Filter 'software-*.jsonl' |
                Copy-Item -Destination $destination
        }
    }
} finally {
    $item=Get-Item -LiteralPath $folder
    if ($item.Parent.FullName -eq $base -and $item.Name -match '^[0-9a-f]{32}$' -and !($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        Remove-Item -LiteralPath $item.FullName -Recurse -Force
    }
}
