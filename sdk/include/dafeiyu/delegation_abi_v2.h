#pragma once
#include <dafeiyu/tool_abi_v2.h>
#define DFY_V2_DELEGATION_INTERFACE "dfy.delegation"
#define DFY_V2_DELEGATION_VERSION UINT32_C(1)
#pragma pack(push, 8)
// 插件对已加载实例提供一种领域委托，绑定串必须能区分真实对象或账号的更换。
typedef struct dfy_v2_delegation_description {
    uint32_t struct_size;
    uint32_t reserved;
    dfy_v2_string_view binding,description;
} dfy_v2_delegation_description;
// 查不到原号返回 NOT_FOUND；成功回执的接纳、实效、退出分别报告。
typedef struct dfy_v2_delegation_receipt {
    uint32_t struct_size,accepted,effect,exited;
    dfy_v2_string_view detail;
} dfy_v2_delegation_receipt;
// 所有调用限宿主业务线程、非阻塞，不得抛异常；返回字符串借用到下一次实例调用。
typedef struct dfy_v2_delegation_api {
    dfy_v2_api_header header;
    // 只读取得当前对象和可受理目标；绑定最多 128 字节，描述最多 512 字节。
    dfy_v2_status (DFY_V2_CALL *describe)(dfy_v2_instance*,dfy_v2_delegation_description*,dfy_v2_error*);
    // 按原号及对象接纳已批准目标；提供方保存按号查证的依据，成功仅表示接纳，INVALID_ARGUMENT 与 BUSY 保证未派发。
    dfy_v2_status (DFY_V2_CALL *start)(dfy_v2_instance*,dfy_v2_string_view ref,dfy_v2_string_view binding,
        dfy_v2_string_view goal,dfy_v2_error*);
    // 只读核对原号和绑定，返回 DFY_V2_TOOL_* 实效及至多 2048 字节的原回执。
    dfy_v2_status (DFY_V2_CALL *read)(dfy_v2_instance*,dfy_v2_string_view ref,dfy_v2_string_view binding,
        dfy_v2_delegation_receipt*,dfy_v2_error*);
    // 幂等通知原工作撤销；OK 仅表示收到请求，退出和实效由 read 查证。
    dfy_v2_status (DFY_V2_CALL *cancel)(dfy_v2_instance*,dfy_v2_string_view ref,dfy_v2_string_view binding,dfy_v2_error*);
} dfy_v2_delegation_api;
#pragma pack(pop)
