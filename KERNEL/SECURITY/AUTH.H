#pragma once

#define AUTH_USER_MAX 32
#define AUTH_PASS_MAX 64

#define ROLE_GUEST 0
#define ROLE_USER 1
#define ROLE_ADMIN 2

typedef struct {
  char name[AUTH_USER_MAX];
  int uid;
  int role;
} auth_user_t;

void auth_init(void);
int auth_verify(const char *user, const char *pass);
int auth_login(const char *user, const char *pass);
int auth_login_session(const char *user);
void auth_logout(void);
int auth_is_logged_in(void);
const auth_user_t *auth_current(void);
const char *auth_username(void);
int auth_is_admin(void);
int auth_add_user(const char *user, const char *pass, int role);
int auth_del_user(const char *user);
void auth_show_users(void);
int auth_list_users(auth_user_t *out, int max);
