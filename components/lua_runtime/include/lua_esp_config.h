#pragma once

/* Keep Lua 5.4.9 upstream sources untouched while targeting ESP-IDF newlib */
#define LUA_USE_POSIX
#define l_system(cmd) ((cmd) == NULL ? 0 : -1)
#define l_popen(L, c, m) ((void)(c), (void)(m), luaL_error((L), "'popen' not supported"), (FILE *)0)
#define l_pclose(L, file) ((void)(L), (void)(file), -1)

#define LUAI_THROW(L, c) longjmp((c)->b, 1)
#define LUAI_TRY(L, c, a) if (setjmp((c)->b) == 0) { a }
#define luai_jmpbuf jmp_buf
