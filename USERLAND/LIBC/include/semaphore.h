#pragma once
typedef struct { int v; } sem_t;
int sem_init(sem_t *s, int pshared, unsigned int v);
int sem_wait(sem_t *s);
int sem_post(sem_t *s);
int sem_destroy(sem_t *s);
