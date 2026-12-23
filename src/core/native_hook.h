/*
 * native_hook.h - turns on the run-time decode cache (nes.c) for the game being started, unless
 * --interp asked for the plain interpreter.
 */
#ifndef NATIVE_HOOK_H
#define NATIVE_HOOK_H
void native_hook_select(int game_no);   /* call after nes_load */
int native_hook_active(void);           /* 1 if the current game has native code */
void native_hook_disable(void);         /* --interp: interpreter only, for comparison */
#endif
