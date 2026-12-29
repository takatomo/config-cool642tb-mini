/* 電池の減り方の記録（batlog.c）。設定アプリが、これをもとに「あと何日もつか」を予測する */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define NPC_ASK_MV 100 /* 右手 → 左手：電池の電圧を教えて（nkcfg の param1）。前のファームの左手は、知らない番号なので無視する */

void nakano_batlog_cmd(char *args, char *reply, size_t size); /* 右手：設定アプリの命令 batlog */
void nakano_batlog_answer(void);                             /* 左手：聞かれたので、電圧を右手に送る */
