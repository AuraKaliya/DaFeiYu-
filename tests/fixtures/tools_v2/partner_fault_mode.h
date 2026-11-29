#pragma once
// 测试角色宣告启动却漏建信箱；主动停止后退出闸门仍关闭。
#define DFY_TEST_PARTNER_MISSING_MAILBOX 100u
// 允许原实例在下次读取时报告已经退出。
#define DFY_TEST_PARTNER_ALLOW_EXIT 101u
// 第一次补偿停止返回忙，下一次由原实例正常接纳。
#define DFY_TEST_PARTNER_REJECT_FIRST_STOP 102u
