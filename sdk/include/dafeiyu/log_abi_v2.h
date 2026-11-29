#pragma once
#include <dafeiyu/plugin_abi_v2.h>
#define DFY_V2_LOG_INTERFACE "dfy.software.log"
#define DFY_V2_LOG_VERSION UINT32_C(1)
#pragma pack(push, 8)
// 来源与工作均以原身份提交，可选文本为空视图，宿主只在调用期间借用。
typedef struct dfy_v2_log_context {
    uint64_t session, turn, step, attempt, invocation;
    dfy_v2_string_view work, trigger_kind, trigger_event, trigger_id;
} dfy_v2_log_context;
typedef struct dfy_v2_log_api {
    dfy_v2_api_header header;
    // 在宿主线程登记事件 JSON 定义，成功写出仅对本实例有效的句柄，重复登记幂等。
    dfy_v2_status (DFY_V2_CALL *define)(dfy_v2_string_view definition, dfy_v2_handle* handle, dfy_v2_error* error);
    // 在宿主线程接纳已登记字段的 JSON 对象，可空上下文，成功表示已排队。
    dfy_v2_status (DFY_V2_CALL *submit)(dfy_v2_handle handle, const dfy_v2_log_context* context,
        dfy_v2_string_view content, dfy_v2_error* error);
} dfy_v2_log_api;
#pragma pack(pop)
