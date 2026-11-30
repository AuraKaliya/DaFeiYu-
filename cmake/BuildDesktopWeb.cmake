cmake_minimum_required(VERSION 3.28)
if(NOT ASSET_DIR)
  message(FATAL_ERROR "Missing desktop asset directory")
endif()
if(NOT STATE_DIR)
  set(STATE_DIR "${ASSET_DIR}.build")
endif()

# 按相对路径和内容计算指纹，文件改名或删除也会使上次结果失效。
function(web_digest result root)
  set(records "")
  foreach(relative IN LISTS ARGN)
    file(SHA256 "${root}/${relative}" digest)
    string(APPEND records "${digest} ${relative}\n")
  endforeach()
  string(SHA256 digest "${records}")
  set(${result} "${digest}" PARENT_SCOPE)
endfunction()

# 各配置与同源码的独立构建目录共用 node_modules，安装、检查和发布沿用同一把锁。
file(LOCK "${LOCK_FILE}" TIMEOUT 300)
set(modules "${WEB_DIR}/node_modules")
set(installed_stamp "${modules}/.dfy-install.sha256")
web_digest(dependencies "${WEB_DIR}" package.json package-lock.json)
if(EXISTS "${installed_stamp}")
  file(READ "${installed_stamp}" installed)
elseif(EXISTS "${modules}/.package-lock.json" AND
       NOT "${WEB_DIR}/package.json" IS_NEWER_THAN "${modules}/.package-lock.json" AND
       NOT "${WEB_DIR}/package-lock.json" IS_NEWER_THAN "${modules}/.package-lock.json")
  # 首次使用指纹时，已有工作区沿用原来的安装有效性判定。
  set(installed "${dependencies}")
endif()
if(NOT installed STREQUAL dependencies OR NOT EXISTS "${modules}/.bin/vue-tsc.cmd" OR
   NOT EXISTS "${modules}/.bin/vite.cmd" OR NOT EXISTS "${modules}/.package-lock.json")
  file(REMOVE "${installed_stamp}")
  execute_process(COMMAND "${NPM}" ci --no-audit --no-fund WORKING_DIRECTORY "${WEB_DIR}" COMMAND_ERROR_IS_FATAL ANY)
endif()
if(NOT installed STREQUAL dependencies OR NOT EXISTS "${installed_stamp}")
  file(WRITE "${installed_stamp}" "${dependencies}")
endif()

# 桌面入口、Frame 和通用许可收集器属于本包。MC Trace 查看器及插件静态资源各有自己的入口。
file(GLOB_RECURSE sources LIST_DIRECTORIES false RELATIVE "${WEB_DIR}" "${WEB_DIR}/src/*" "${WEB_DIR}/frames/*")
file(GLOB config LIST_DIRECTORIES false RELATIVE "${WEB_DIR}"
  "${WEB_DIR}/*.html" "${WEB_DIR}/*.ts" "${WEB_DIR}/*.js" "${WEB_DIR}/*.mjs" "${WEB_DIR}/*.css"
  "${WEB_DIR}/tsconfig.json" "${WEB_DIR}/.env" "${WEB_DIR}/.env.local" "${WEB_DIR}/.env.production" "${WEB_DIR}/.env.production.local")
list(REMOVE_ITEM config "vite.mc-trace.config.ts")
# 聊天里的默认大肥鱼沿用原生托盘图标，两处发布随同一原件更新。
if(EXISTS "${WEB_DIR}/../../../modules/native_tray/resources/dafeiyu.ico")
  list(APPEND sources "../../../modules/native_tray/resources/dafeiyu.ico")
endif()
web_digest(source_digest "${WEB_DIR}" ${config} ${sources})
file(SHA256 "${CMAKE_CURRENT_LIST_FILE}" script_digest)
string(SHA256 input "${source_digest}\n${dependencies}\n${script_digest}\n${NPM}\n$ENV{NODE_ENV}")

file(GLOB_RECURSE published LIST_DIRECTORIES false RELATIVE "${ASSET_DIR}" "${ASSET_DIR}/*")
web_digest(output "${ASSET_DIR}" ${published})
set(stamp "${STATE_DIR}/complete.sha256")
if(EXISTS "${stamp}")
  file(READ "${stamp}" complete)
  if(complete STREQUAL "${input}\n${output}")
    return()
  endif()
endif()

# Vite 先在配置私有目录完成类型检查和打包。途中失败可保留原页面，下一次从未完成的状态重试。
file(MAKE_DIRECTORY "${STATE_DIR}")
file(REMOVE "${stamp}")
set(stage "${STATE_DIR}/dist")
execute_process(COMMAND "${NPM}" run build -- --outDir "${stage}" --emptyOutDir
  WORKING_DIRECTORY "${WEB_DIR}" COMMAND_ERROR_IS_FATAL ANY)
foreach(entry IN ITEMS index.html main-panel.html frames/index.html licenses/packages.json)
  if(NOT EXISTS "${stage}/${entry}")
    message(FATAL_ERROR "Missing desktop asset: ${entry}")
  endif()
endforeach()

# 先发布完整新包，再清理退出的文件。所有复制成功之后才记录该配置的完成指纹。
file(GLOB_RECURSE generated LIST_DIRECTORIES false RELATIVE "${stage}" "${stage}/*")
foreach(relative IN LISTS generated)
  cmake_path(GET relative PARENT_PATH directory)
  file(MAKE_DIRECTORY "${ASSET_DIR}/${directory}")
  file(COPY_FILE "${stage}/${relative}" "${ASSET_DIR}/${relative}" ONLY_IF_DIFFERENT INPUT_MAY_BE_RECENT)
endforeach()
list(REMOVE_ITEM published ${generated})
foreach(retired IN LISTS published)
  file(REMOVE "${ASSET_DIR}/${retired}")
  if(EXISTS "${ASSET_DIR}/${retired}")
    message(FATAL_ERROR "Unable to retire desktop asset: ${retired}")
  endif()
endforeach()
web_digest(output "${stage}" ${generated})
file(WRITE "${stamp}.tmp" "${input}\n${output}")
file(RENAME "${stamp}.tmp" "${stamp}")
