// Replace only this sandboxed child. Darwin stops the new image before main.
#include <spawn.h>
#include <unistd.h>
int main(int argc, char **argv, char **env) {
    posix_spawnattr_t attr;
    if (argc < 2 || argv[1][0] != '/' || posix_spawnattr_init(&attr) ||
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETEXEC | POSIX_SPAWN_START_SUSPENDED))
        return 125;
    return posix_spawn(NULL, argv[1], NULL, &attr, argv + 1, env) ? 126 : 127;
}
