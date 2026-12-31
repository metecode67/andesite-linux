/* A bounded snapshot of local account and group names for setup UI checks. */
#pragma once
#include <stdbool.h>

typedef struct AccountNames AccountNames;

AccountNames *account_names_read(const char *passwd_path, const char *group_path);
void account_names_free(AccountNames *names);
bool account_names_contains(const AccountNames *names, const char *name);
