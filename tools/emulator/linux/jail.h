#ifndef JAIL_H
#define JAIL_H


int jail_init(void);
int jail_follow(char *path, size_t size);
int jail_entry(char *path, size_t size);
void jail_release(void);

#endif
