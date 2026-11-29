# 用正式只读 CLI 按渠道和原提交号查询，先验证文件覆盖再交付事件。
function Read-ChatEvidence([string]$Cli,[string]$ProfilePath,[string]$Source,[string]$Submission) {
    if (Test-Path -LiteralPath (Join-Path $ProfilePath 'trace/events.jsonl')) { throw 'Trace must be disabled' }
    $options = @('--type','chat.main','--field',("content.source="+$Source))
    if ($Submission) { $options += @('--field',("content.submission="+$Submission)) }
    $lines = @(& $Cli --log-query (Join-Path $ProfilePath 'logs') @options | ForEach-Object { $_ | ConvertFrom-Json })
    if ($LASTEXITCODE -ne 0 -or !$lines[-1].ok -or @($lines[-1].files | Where-Object { $_.dropped -or $_.partialTail -or $_.missingSegmentsBefore }).Count) {
        throw 'Software log query did not cover all submitted facts'
    }
    $lines | Where-Object kind -eq record | ForEach-Object { $_.record }
}

# 核对直送只有一次落库，业务线程确实启动了一轮且没有排队。
function Check-ChatAdmission($Facts) {
    $stored = @($Facts | Where-Object event -eq 'input.stored')
    $admitted = @($Facts | Where-Object event -eq 'input.admission')
    if ($stored.Count -ne 1 -or $admitted.Count -ne 1 -or $admitted[0].content.state -ne 'accepted' -or
        !$admitted[0].session -or !$admitted[0].turn -or $stored[0].content.message -ne $admitted[0].content.message) {
        throw 'Missing independent storage and direct admission evidence'
    }
    return $admitted[0]
}

# 由原提交单独核对业务结算、唯一实写与同文复用，并返回已证渠道消息号。
function Check-ChatReply($Facts,[string]$Result,[bool]$Reused) {
    $admission = Check-ChatAdmission $Facts
    $settled = @($Facts | Where-Object event -eq 'turn.settled')
    $commits = @($Facts | Where-Object event -eq 'reply.committed')
    $copies = @($Facts | Where-Object event -eq 'reply.reused')
    foreach ($row in @($settled)+@($commits)+@($copies)) {
        if (!$row.content.conversation -or $row.content.conversation -ne $admission.content.conversation -or $row.instance -ne $admission.instance -or $row.session -ne $admission.session -or $row.turn -ne $admission.turn -or
            $row.content.message -ne $admission.content.message) { throw 'Reply evidence changed the original run or input' }
    }
    if ($settled.Count -ne 1 -or $settled[0].content.state -ne $Result -or $copies.Count -ne [int]$Reused) { throw 'Invalid turn settlement or reuse count' }
    if ($Result -eq 'failed') {
        if ($settled[0].content.disposition -ne 'no_answer' -or $commits.Count) { throw 'Failed fixture recorded a final reply' }
        return
    }
    if ($settled[0].content.disposition -ne 'user_text' -or $commits.Count -ne 1 -or $commits[0].content.state -ne 'delivered' -or
        !$commits[0].content.delivery -or !$commits[0].content.channelMessage) { throw 'Original delivery has no channel commit' }
    if ($Reused -and ($copies[0].content.delivery -ne $commits[0].content.delivery -or $copies[0].content.channelMessage -ne $commits[0].content.channelMessage)) {
        throw 'Reused answer did not resolve the original channel row'
    }
    return $commits[0].content.channelMessage
}
