#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

int main(void) {
    pid_t pid = -1;
    char* argv[] = {"/bin/true", NULL};
    int rc = posix_spawn(&pid, "/bin/true", NULL, NULL, argv, environ);
    if (rc != 0 || pid <= 0) {
        fprintf(stderr, "posix_spawn failed: rc=%d pid=%d\n", rc, (int)pid);
        return 1;
    }
    int st = 0;
    if (waitpid(pid, &st, 0) != pid || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        fprintf(stderr, "posix_spawn waitpid failed: status=0x%x\n", st);
        return 2;
    }

    pid_t vpid = vfork();
    if (vpid < 0) {
        perror("vfork");
        return 3;
    }
    if (vpid == 0) {
        execl("/bin/true", "true", (char*)NULL);
        _exit(127);
    }
    st = 0;
    if (waitpid(vpid, &st, 0) != vpid || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        fprintf(stderr, "vfork waitpid failed: status=0x%x\n", st);
        return 4;
    }

    printf("SPAWN_VFORK_PASS\n");
    return 0;
}
