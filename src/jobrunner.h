#ifndef JOBRUNNER_H
#define JOBRUNNER_H

enum job_state {
    JOB_QUEUED,
    JOB_RUNNING,
    JOB_DONE,
    JOB_KILLED,
    JOB_CANCELLED
};

enum job_kill_reason {
    JOB_KILL_TIMEOUT,
    JOB_KILL_SIGNAL
};

struct job_request {
    /* The callee copies the command if it stores it. */
    const char *command;
    unsigned int timeout_seconds;
    unsigned int priority;
};

struct job_result {
    enum job_state state;
    int exit_code;                   /* JOB_DONE */
    enum job_kill_reason kill_reason; /* JOB_KILLED */
    int signal_number;               /* JOB_KILLED with JOB_KILL_SIGNAL */
};

#endif
