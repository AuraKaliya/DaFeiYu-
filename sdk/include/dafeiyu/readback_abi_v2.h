#pragma once
#include <dafeiyu/tool_abi_v2.h>
#define DFY_V2_READBACK_INTERFACE "dfy.task.readback"
#define DFY_V2_READBACK_VERSION UINT32_C(1)
#pragma pack(push,8)
// 由领域辨认无参只读工具的输出；绑定串表示原工具所观察的稳定对象。
typedef struct dfy_v2_readback_value {
    uint32_t struct_size,recognized,legacy,reserved;
    dfy_v2_string_view binding,legacy_package_version;
} dfy_v2_readback_value;
typedef struct dfy_v2_readback_api {
    dfy_v2_api_header header;
    // 宿主线程只读检查期望值或读回；legacy 明确声明该对象兼容旧档案，绑定借用至下次调用。
    dfy_v2_status (DFY_V2_CALL *classify)(dfy_v2_instance*,dfy_v2_string_view reader,dfy_v2_string_view value,
        dfy_v2_readback_value*,dfy_v2_error*);
} dfy_v2_readback_api;
#pragma pack(pop)
