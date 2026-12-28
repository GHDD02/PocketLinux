#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <unistd.h>

static const key_t session_key = 0x504c58;

static int session(const char *role) {
    sigset_t blocked;
    assert(sigprocmask(SIG_SETMASK, NULL, &blocked) == 0);
    assert(!sigismember(&blocked, SIGCHLD) && !sigismember(&blocked, SIGTERM));
    assert(!sigismember(&blocked, SIGINT) && !sigismember(&blocked, SIGPIPE));
    if (!strcmp(role, "peer")) {
        int id = shmget(session_key, 0, 0);
        assert(id >= 0);
        char *data = shmat(id, NULL, 0);
        assert(data != (void *)-1 && !strcmp(data, "first"));
        struct shmid_ds st;
        assert(shmctl(id, IPC_STAT, &st) == 0 && st.shm_nattch == 2);
        strcpy(data, "second");
        assert(shmdt(data) == 0);
        assert(close(open("/tmp/peer-done", O_CREAT | O_WRONLY, 0600)) == 0);
        return 0;
    }
    if (!strcmp(role, "independent")) {
        assert(shmget(session_key, 0, 0) == -1 && errno == ENOENT);
        int id = shmget(session_key, 64, IPC_CREAT | IPC_EXCL | 0600);
        assert(id >= 0);
        char *data = shmat(id, NULL, 0);
        assert(data != (void *)-1 && *data == 0);
        strcpy(data, "separate");
        assert(shmdt(data) == 0 && shmctl(id, IPC_RMID, NULL) == 0);
        return 0;
    }
    assert(!strcmp(role, "desktop"));
    int id = shmget(session_key, 127, IPC_CREAT | IPC_EXCL | 0600);
    assert(id >= 0);
    char *data = shmat(id, NULL, 0);
    assert(data != (void *)-1);
    strcpy(data, "first");
    assert(close(open("/tmp/desktop-ready", O_CREAT | O_WRONLY, 0600)) == 0);
    for (int i = 0; i < 500 && access("/tmp/peer-done", F_OK) != 0; i++) usleep(20000);
    assert(!strcmp(data, "second"));
    assert(shmdt(data) == 0 && shmctl(id, IPC_RMID, NULL) == 0);
    puts("SYSV_SESSION_PASS");
    return 0;
}

static void check_lifecycle(void) {
    const key_t key = 4321;
    int id = shmget(key, 123, IPC_CREAT | IPC_EXCL | 0600);
    assert(id >= 0);
    assert(shmget(key, 124, 0) == -1 && errno == EINVAL);
    assert(shmget(key, 0, IPC_CREAT | IPC_EXCL) == -1 && errno == EEXIST);
    assert(shmdt(NULL) == -1 && errno == EINVAL);
    char *p = shmat(id, NULL, 0);
    assert(p != (void *)-1);
    strcpy(p, "safe");
    assert(shmat(id, p, 0) == (void *)-1 && errno == EINVAL && !strcmp(p, "safe"));
    assert(shmat(id, p + 1, 0) == (void *)-1 && errno == EINVAL);
    struct shmid_ds st;
    assert(shmctl(id, IPC_STAT, &st) == 0);
    assert(st.shm_segsz == 123 && st.shm_nattch == 1 && st.shm_cpid == getpid());
    // A child can attach explicitly, then either exit or replace its process image.
    for (int exec = 0; exec <= 1; exec++) {
        pid_t child = fork();
        assert(child >= 0);
        if (!child) {
            assert(shmat(id, NULL, SHM_RDONLY) != (void *)-1);
            if (exec) execl("/bin/true", "true", (char *)NULL);
            _exit(exec ? 127 : 0);
        }
        int status;
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
        assert(shmctl(id, IPC_STAT, &st) == 0 && st.shm_nattch == 1);
    }
    st.shm_perm.uid = 42;
    st.shm_perm.gid = 43;
    assert(shmctl(id, IPC_SET, &st) == 0 && shmctl(id, IPC_STAT, &st) == 0);
    assert(st.shm_perm.cuid == 0 && st.shm_perm.cgid == 0);
    assert(st.shm_perm.uid == 42 && st.shm_perm.gid == 43);
    assert(shmctl(id, IPC_RMID, NULL) == 0);
    assert(shmctl(id, IPC_STAT, &st) == 0 && (st.shm_perm.mode & SHM_DEST));
    assert(shmget(key, 0, 0) == -1 && errno == ENOENT);
    int replacement = shmget(key, 123, IPC_CREAT | IPC_EXCL | 0600);
    assert(replacement >= 0 && replacement != id && !strcmp(p, "safe"));
    assert(shmdt(p) == 0);
    assert(shmctl(id, IPC_STAT, &st) == -1 && errno == EINVAL);
    assert(shmctl(replacement, IPC_RMID, NULL) == 0);
}

int main(int argc, char **argv) {
    if (argc > 1) return session(argv[1]);
    check_lifecycle();
    int id = shmget(IPC_PRIVATE, 4096, IPC_CREAT | 0666);
    if (id < 0) { perror("shmget"); return 1; }

    char* p = (char*)shmat(id, NULL, 0);
    if (p == (char*)-1) { perror("shmat parent"); return 1; }
    strcpy(p, "INIT");

    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return 1; }
    if (pid == 0) {
        if (shmdt(p)) _exit(5);  // Detaching the inherited mapping must not remove the parent.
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
    struct shmid_ds st;
    assert(shmctl(id, IPC_STAT, &st) == 0 && st.shm_nattch == 1);
    if (shmdt(p) != 0) { perror("shmdt parent"); return 1; }
    if (shmctl(id, IPC_RMID, NULL) != 0) { perror("shmctl IPC_RMID"); return 1; }

    printf("SYSVSHM_PASS\n");
    return 0;
}
