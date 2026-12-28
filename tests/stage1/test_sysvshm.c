#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void) {
    int id = shmget(IPC_PRIVATE, 4096, IPC_CREAT | 0666);
    if (id < 0) { perror("shmget"); return 1; }

    char* p = (char*)shmat(id, NULL, 0);
    if (p == (char*)-1) { perror("shmat parent"); return 1; }
    strcpy(p, "INIT");

    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return 1; }
    if (pid == 0) {
        char* cp = (char*)shmat(id, NULL, 0);
        if (cp == (char*)-1) { perror("shmat child"); _exit(2); }
        if (strcmp(cp, "INIT") != 0) _exit(3);
        strcpy(cp, "FROM_CHILD_OK");
        if (shmdt(cp) != 0) _exit(4);
        _exit(0);
    }

    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "FAIL child status=%d\n", status);
        return 1;
    }

    if (strcmp(p, "FROM_CHILD_OK") != 0) {
        fprintf(stderr, "FAIL parent saw '%s'\n", p);
        return 1;
    }
    if (shmdt(p) != 0) { perror("shmdt parent"); return 1; }
    if (shmctl(id, IPC_RMID, NULL) != 0) { perror("shmctl IPC_RMID"); return 1; }

    printf("SYSVSHM_PASS\n");
    return 0;
}
