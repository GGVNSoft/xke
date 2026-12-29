#include "AUTH.H"
#include "FAT32.H"
#include "PRINTF.H"
#include "STRING.H"

#define PASSWD_PATH "/ETC/passwd"
#define SHADOW_PATH "/ETC/shadow"

static auth_user_t current;
static int logged_in;

static int read_text_file(const char *path, char *buf, u32 max) {
  if (!buf || max == 0)
    return -1;
  u32 len = 0;
  if (fat32_read_file(path, (u8 *)buf, max - 1, &len) != 0) {
    buf[0] = 0;
    return -1;
  }
  if (len >= max)
    len = max - 1;
  buf[len] = 0;
  return (int)len;
}

static int append_text(const char *path, const char *text) {
  return fat32_append_file(path, (const u8 *)text, (u32)strlen(text));
}

static int ensure_file(const char *path) {
  if (fat32_touch(path) != 0)
    return -1;
  return 0;
}

static void make_salt(char salt[9], int seed) {
  u32 value = 0x9E3779B9u ^ (u32)seed;
  static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789";
  for (int i = 0; i < 8; i++) {
    value = value * 1103515245u + 12345u;
    salt[i] = alphabet[(value >> 16) % 36];
  }
  salt[8] = 0;
}

static void hash_hex(const char *salt, const char *pass, char out[9]) {
  u32 hash = 2166136261u;
  for (const char *p = salt; p && *p; p++) {
    hash ^= (u8)*p;
    hash *= 16777619u;
  }
  for (const char *p = pass; p && *p; p++) {
    hash ^= (u8)*p;
    hash *= 16777619u;
  }
  static const char hex[] = "0123456789abcdef";
  for (int i = 7; i >= 0; i--) {
    out[i] = hex[hash & 15];
    hash >>= 4;
  }
  out[8] = 0;
}

static int find_user(const char *name, int *uid, int *role) {
  if (!name)
    return -1;
  char buf[2048];
  int n = read_text_file(PASSWD_PATH, buf, sizeof(buf));
  if (n <= 0)
    return -1;
  u32 pos = 0;
  while (pos < (u32)n) {
    char uname[AUTH_USER_MAX];
    int k = 0;
    while (pos < (u32)n && buf[pos] != ':' && k < AUTH_USER_MAX - 1)
      uname[k++] = buf[pos++];
    uname[k] = 0;
    if (pos >= (u32)n || buf[pos] != ':')
      break;
    pos++;
    int value = 0;
    while (pos < (u32)n && buf[pos] >= '0' && buf[pos] <= '9')
      value = value * 10 + (buf[pos++] - '0');
    if (pos >= (u32)n || buf[pos] != ':')
      break;
    pos++;
    int user_role = ROLE_USER;
    if (pos < (u32)n && buf[pos] == 'a')
      user_role = ROLE_ADMIN;
    else if (pos < (u32)n && buf[pos] == 'g')
      user_role = ROLE_GUEST;
    while (pos < (u32)n && buf[pos] != '\n')
      pos++;
    if (pos < (u32)n)
      pos++;
    if (strcmp(uname, name) == 0) {
      if (uid)
        *uid = value;
      if (role)
        *role = user_role;
      return 0;
    }
  }
  return -1;
}

static int find_shadow(const char *name, char hash[9], char salt[9]) {
  if (!name)
    return -1;
  char buf[2048];
  int n = read_text_file(SHADOW_PATH, buf, sizeof(buf));
  if (n <= 0)
    return -1;
  u32 pos = 0;
  while (pos < (u32)n) {
    char uname[AUTH_USER_MAX];
    int k = 0;
    while (pos < (u32)n && buf[pos] != ':' && k < AUTH_USER_MAX - 1)
      uname[k++] = buf[pos++];
    uname[k] = 0;
    if (pos >= (u32)n || buf[pos] != ':')
      break;
    pos++;
    char uh[16];
    k = 0;
    while (pos < (u32)n && buf[pos] != ':' && k < 15)
      uh[k++] = buf[pos++];
    uh[k] = 0;
    if (pos >= (u32)n || buf[pos] != ':')
      break;
    pos++;
    char us[16];
    k = 0;
    while (pos < (u32)n && buf[pos] != '\n' && k < 8)
      us[k++] = buf[pos++];
    us[k] = 0;
    while (pos < (u32)n && buf[pos] != '\n')
      pos++;
    if (pos < (u32)n)
      pos++;
    if (strcmp(uname, name) == 0) {
      memcpy(hash, uh, 9);
      memcpy(salt, us, 9);
      return 0;
    }
  }
  return -1;
}

void auth_init(void) {
  logged_in = 0;
  current.uid = -1;
  current.role = ROLE_GUEST;
  current.name[0] = 0;
  if (!fat32_mounted())
    return;
  fat32_mkdir("/ETC");
  ensure_file(PASSWD_PATH);
  ensure_file(SHADOW_PATH);
  int uid, role;
  if (find_user("root", &uid, &role) != 0)
    (void)auth_add_user("root", "root", ROLE_ADMIN);
}

int auth_add_user(const char *user, const char *pass, int role) {
  if (!user || !pass || !user[0] || strlen(user) >= AUTH_USER_MAX ||
      strlen(pass) >= AUTH_PASS_MAX)
    return -1;
  if (!fat32_mounted())
    return -1;
  int uid, existing_role;
  if (find_user(user, &uid, &existing_role) == 0)
    return -1;

  int max_uid = 0;
  char passwd[2048];
  int n = read_text_file(PASSWD_PATH, passwd, sizeof(passwd));
  if (n > 0)
    for (int i = 0; i < n; i++)
      if (passwd[i] == '\n')
        max_uid++;
  uid = max_uid + 1;

  const char *role_name = role == ROLE_ADMIN   ? "admin"
                          : role == ROLE_GUEST ? "guest"
                                               : "user";
  char line[128];
  int p = 0;
  for (const char *s = user; *s && p < 100; s++)
    line[p++] = *s;
  line[p++] = ':';
  char num[12];
  int nt = 0;
  int value = uid;
  if (!value)
    num[nt++] = '0';
  else {
    char rev[12];
    int rt = 0;
    while (value) {
      rev[rt++] = (char)('0' + value % 10);
      value /= 10;
    }
    while (rt)
      num[nt++] = rev[--rt];
  }
  for (int i = 0; i < nt && p < 120; i++)
    line[p++] = num[i];
  line[p++] = ':';
  for (const char *s = role_name; *s && p < 126; s++)
    line[p++] = *s;
  line[p++] = '\n';
  line[p] = 0;
  if (append_text(PASSWD_PATH, line) != 0)
    return -1;

  char salt[9];
  make_salt(salt, uid);
  char hash[9];
  hash_hex(salt, pass, hash);
  p = 0;
  memset(line, 0, sizeof(line));
  for (const char *s = user; *s && p < 100; s++)
    line[p++] = *s;
  line[p++] = ':';
  memcpy(line + p, hash, 8);
  p += 8;
  line[p++] = ':';
  memcpy(line + p, salt, 8);
  p += 8;
  line[p++] = '\n';
  line[p] = 0;
  if (append_text(SHADOW_PATH, line) != 0)
    return -1;
  return 0;
}

int auth_verify(const char *user, const char *pass) {
  if (!user || !pass)
    return -1;
  int uid = 0, role = ROLE_USER;
  if (find_user(user, &uid, &role) != 0)
    return -1;
  char expected[9], salt[9], computed[9];
  if (find_shadow(user, expected, salt) != 0)
    return -2;
  hash_hex(salt, pass, computed);
  return strcmp(expected, computed) == 0 ? 0 : -3;
}

int auth_login(const char *user, const char *pass) {
  int rc = auth_verify(user, pass);
  if (rc != 0)
    return rc;
  int uid = 0, role = ROLE_USER;
  (void)find_user(user, &uid, &role);
  int i = 0;
  while (user[i] && i < AUTH_USER_MAX - 1) {
    current.name[i] = user[i];
    i++;
  }
  current.name[i] = 0;
  current.uid = uid;
  current.role = role;
  logged_in = 1;
  return 0;
}

/* Open a session for an account that was authenticated by someone else:
 * the SSH server checks the password or the key in its own protocol and
 * only then hands the user name over, so no secret is available here. */
int auth_login_session(const char *user) {
  int uid = 0, role = ROLE_USER;
  if (find_user(user, &uid, &role) != 0)
    return -1;
  int i = 0;
  while (user[i] && i < AUTH_USER_MAX - 1) {
    current.name[i] = user[i];
    i++;
  }
  current.name[i] = 0;
  current.uid = uid;
  current.role = role;
  logged_in = 1;
  return 0;
}

void auth_logout(void) {
  logged_in = 0;
  current.name[0] = 0;
  current.uid = -1;
  current.role = ROLE_GUEST;
}
int auth_is_logged_in(void) { return logged_in; }
const auth_user_t *auth_current(void) { return &current; }
const char *auth_username(void) { return logged_in ? current.name : "guest"; }
int auth_is_admin(void) { return logged_in && current.role == ROLE_ADMIN; }

int auth_list_users(auth_user_t *out, int max) {
  if (!out || max <= 0)
    return 0;
  char buf[2048];
  int n = read_text_file(PASSWD_PATH, buf, sizeof(buf));
  if (n <= 0)
    return 0;
  int count = 0;
  u32 pos = 0;
  while (pos < (u32)n && count < max) {
    int k = 0;
    char name[AUTH_USER_MAX];
    while (pos < (u32)n && buf[pos] != ':' && k < AUTH_USER_MAX - 1)
      name[k++] = buf[pos++];
    name[k] = 0;
    if (pos >= (u32)n || buf[pos] != ':')
      break;
    pos++;
    int uid = 0;
    while (pos < (u32)n && buf[pos] >= '0' && buf[pos] <= '9')
      uid = uid * 10 + (buf[pos++] - '0');
    if (pos >= (u32)n || buf[pos] != ':')
      break;
    pos++;
    int role = ROLE_USER;
    if (buf[pos] == 'a')
      role = ROLE_ADMIN;
    else if (buf[pos] == 'g')
      role = ROLE_GUEST;
    while (pos < (u32)n && buf[pos] != '\n')
      pos++;
    if (pos < (u32)n)
      pos++;
    memset(&out[count], 0, sizeof(out[count]));
    memcpy(out[count].name, name, AUTH_USER_MAX);
    out[count].uid = uid;
    out[count].role = role;
    count++;
  }
  return count;
}

void auth_show_users(void) {
  auth_user_t users[8];
  int n = auth_list_users(users, 8);
  kprintf("users: %d\n", n);
  for (int i = 0; i < n; i++)
    kprintf("%s uid=%d role=%d\n", users[i].name, users[i].uid, users[i].role);
}
int auth_del_user(const char *user) {
  (void)user;
  return -1;
}
