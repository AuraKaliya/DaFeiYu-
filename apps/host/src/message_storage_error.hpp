#pragma once
#include <winsqlite/winsqlite3.h>
#include <stdexcept>
#include <string>

namespace dfy::app::message_db {
// 保留 SQLite 原始返回码供诊断分类，异常文本沿用已有调用契约。
struct SqliteError : std::runtime_error {
    int code;
    // 只携带数值返回码，不复制数据库内容或路径。
    explicit SqliteError(int value) : std::runtime_error("messages: SQLite error "+std::to_string(value)),code(value) {}
};
// 依据 SQLite 主返回码分类，扩展码保留在独立数值字段。
inline const char* error_category(int code) noexcept {
    switch (code & 0xff) {
    case SQLITE_BUSY: case SQLITE_LOCKED: return "busy";
    case SQLITE_FULL: return "full";
    case SQLITE_READONLY: return "readonly";
    case SQLITE_CANTOPEN: return "cannot_open";
    case SQLITE_IOERR: return "io";
    case SQLITE_CORRUPT: case SQLITE_NOTADB: return "invalid_database";
    case SQLITE_CONSTRAINT: return "constraint";
    default: return "sqlite";
    }
}
}
