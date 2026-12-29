if(CONFIG_NAKANO_BATTERY_VOLTAGE_DIVIDER OR CONFIG_NAKANO_WHEEL)
  zephyr_library()
  zephyr_library_sources_ifdef(CONFIG_NAKANO_BATTERY_VOLTAGE_DIVIDER drivers/battery/nakano_battery_voltage_divider.c)
  zephyr_library_sources_ifdef(CONFIG_NAKANO_WHEEL drivers/sensor/nakano_wheel.c)
endif()

# ---------------------------------------------------------------------------
# 設定モジュール
#
# キー入力の通知を受け取る順番が大事なので、別ライブラリではなくアプリ本体（app）に組み込む。
# ZMK はリスナー（通知の受け手）を「リンクされる順」に呼ぶ。
#   - jis.c       … PC に送る直前（hid_listener）より前に動く必要がある。モジュールの target_sources は
#                   ZMK 本体のソースより先に登録されるので、ここに書くだけで先頭になる
#   - hold_tap_rt.c … ZMK 本体の hold-tap と同じ場所（behavior_sticky_key.c の直前）に差し込む
#   - combo_rt.c  … hold-tap の後、ZMK の tap-dance と keymap より前
# ---------------------------------------------------------------------------
# app の SOURCES の中で、anchors のうち最初に見つかったファイルの直前に src を差し込む
function(nakano_insert_before src what)
  set(anchors ${ARGN})
  get_target_property(srcs app SOURCES)
  set(out "")
  set(done FALSE)
  foreach(anchor IN LISTS anchors)
    if(done)
      break()
    endif()
    set(out "")
    foreach(s IN LISTS srcs)
      if(NOT done AND s MATCHES "(^|/)${anchor}$")
        list(APPEND out ${src})
        set(done TRUE)
      endif()
      list(APPEND out ${s})
    endforeach()
  endforeach()
  if(NOT done)
    message(FATAL_ERROR "nakano: ZMK の ${anchors} が見つからないため、${what}の処理を正しい順番に置けません")
  endif()
  set_property(TARGET app PROPERTY SOURCES ${out})
endfunction()

function(nakano_place_sources)
  # hold-tap … ZMK 本体の behavior_hold_tap.c があった場所（sticky_key / caps_word の直前）
  nakano_insert_before(${NAKANO_SRC_DIR}/src/hold_tap_rt.c "hold-tap"
    "src/behaviors/behavior_sticky_key\\.c" "src/behaviors/behavior_caps_word\\.c")
  # J+K の2回目を物理キーの割り込みと誤認させない。コンボが先に捕捉して
  # 同じ仮想位置から tap-dance を呼ぶ。非成立の入力は次のリスナーに引き渡す。
  if(CONFIG_ZMK_BEHAVIOR_TAP_DANCE)
    nakano_insert_before(${NAKANO_SRC_DIR}/src/combo_rt.c "コンボ" "src/behaviors/behavior_tap_dance\\.c")
  else()
    nakano_insert_before(${NAKANO_SRC_DIR}/src/combo_rt.c "コンボ" "src/keymap\\.c")
  endif()
endfunction()

# 左右とも：電池の減り方の記録（batlog.c）。左手の電圧の通知を、ほかの処理（節電・キーマップ）より先に受け取るため、いちばん先に置く
target_sources_ifdef(CONFIG_NAKANO_BATLOG app PRIVATE src/batlog.c)

# 左右とも：電池残量の LED、左右で共通の設定（右手から左手へ送る）
if(CONFIG_ZMK_SPLIT OR CONFIG_NAKANO_SETTINGS)
  target_sources(app PRIVATE src/split_cfg.c src/boot_led.c)
  # 異常終了したら、止まったままにせず起動し直す（実機だけ。PC 上の試験では使わない）
  target_sources_ifdef(CONFIG_SOC_SERIES_NRF52X app PRIVATE src/fatal_restart.c)
endif()

# 左手：USB でつないだときだけ、左右のつながりを直す命令を受け付ける（left_usb.c）
if(CONFIG_NAKANO_LEFT_USB_RESET)
  target_sources(app PRIVATE src/left_usb.c)
endif()

# 試験用：ホイールの接点と線をまねる（tests/enc）
if(CONFIG_NAKANO_WHEEL_SIM)
  target_sources(app PRIVATE tests/enc/wheel_sim.c)
endif()
if(CONFIG_NAKANO_SPIN_SIM)
  target_sources(app PRIVATE tests/enc/spin_sim.c)
endif()

if(CONFIG_NAKANO_SETTINGS)
  target_sources(app PRIVATE
    src/cfg_settings.c
    src/key_override.c
    src/jis.c
    src/tb_settings.c
    src/enc_behavior.c
    src/macro_rt.c
    src/tap_dance_rt.c
    src/ball_rt.c
    src/gesture_rt.c
    src/am_exit.c
    src/os_mode.c
  )
  set(NAKANO_SRC_DIR ${CMAKE_CURRENT_LIST_DIR} CACHE INTERNAL "")
  cmake_language(DEFER DIRECTORY ${APPLICATION_SOURCE_DIR} CALL nakano_place_sources)
endif()

if(CONFIG_NAKANO_CONFIG)
  target_sources(app PRIVATE
    src/cfg_core.c
    src/cfg_channel.c
    src/tb_view.c
    src/bt_profiles.c
    src/live.c
    src/split_forget.c
  )
  target_sources_ifdef(CONFIG_NAKANO_CONFIG_HID_USB app PRIVATE src/cfg_hid_usb.c)
  target_sources_ifdef(CONFIG_NAKANO_CONFIG_HID_BLE app PRIVATE src/cfg_hid_ble.c)
  target_sources_ifdef(CONFIG_NAKANO_SLEEP app PRIVATE src/power.c)
  target_sources_ifdef(CONFIG_NAKANO_LINK_REST app PRIVATE src/link_rest.c)
  target_sources_ifdef(CONFIG_NAKANO_STUDIO_TUNNEL app PRIVATE src/studio_tunnel.c)
endif()

# ---------------------------------------------------------------------------
# スタックの使いすぎをビルドで見つける
#
# このモジュールの関数は、起動時の main スレッド（2KB）など、小さなスタックの上で動く。大きな変数を
# スタックに置くと、あふれてファーム全体が止まる（コンボの読み込みで実際に起きた）。
# 1 つの関数が 256 バイトより多くスタックに置いたら、ビルドを失敗させる。大きなものは static にする。
# ---------------------------------------------------------------------------
if(CONFIG_ARM)
  file(GLOB nakano_all_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/src/*.c)
  set_source_files_properties(${nakano_all_sources} TARGET_DIRECTORY app
    PROPERTIES COMPILE_OPTIONS "-Werror=frame-larger-than=256")
endif()

# 接続先の選択後に英数を送る。右手のキーボードビルドでだけ有効。
if(CONFIG_NAKANO_CONFIG AND CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
  target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/behavior_bt_english.c)
  if("${SHIELD}" STREQUAL "cool642tb-mini_R")
    target_compile_definitions(app PRIVATE TAKATOMO_INPUT_ORDER=1)
    target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/host_key.c
                               ${CMAKE_CURRENT_LIST_DIR}/src/ctrl_backspace.c
                               ${CMAKE_CURRENT_LIST_DIR}/src/pointer_order.c)
    zephyr_link_libraries(-Wl,--wrap=input_report)
  endif()
  if(CONFIG_SOC_NRF52840 AND CONFIG_SHIELD_ROBA_R AND CONFIG_NAKANO_CONFIG_HID_USB
     AND "${SHIELD}" STREQUAL "cool642tb-mini_R")
    target_compile_definitions(app PRIVATE TAKATOMO_RADIO_GUARD=1)
    target_sources(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/radio_guard.c
                               ${CMAKE_CURRENT_LIST_DIR}/src/rail_trace.c)
  endif()
  zephyr_link_libraries(-Wl,--wrap=bt_gatt_notify_cb)
  include(${CMAKE_CURRENT_LIST_DIR}/cmake/hid_route.cmake)
  cmake_language(DEFER DIRECTORY ${APPLICATION_SOURCE_DIR} CALL takatomo_route_reports)
endif()

# 6層個人版の右手だけ。リスナーの配置を確定してから同じ位置に組み込む。
if(CONFIG_NAKANO_CONFIG AND CONFIG_ZMK_SPLIT_ROLE_CENTRAL AND "${SHIELD}" STREQUAL "cool642tb-mini_R")
  include(${CMAKE_CURRENT_LIST_DIR}/cmake/input_order.cmake)
  cmake_language(DEFER DIRECTORY ${APPLICATION_SOURCE_DIR} CALL takatomo_input_order)
endif()
