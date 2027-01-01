/*
 *  Copyright 2016 CUBRID Corporation
 *
 *   Licensed under the Apache License, Version 2.0 (the "License");
 *   you may not use this file except in compliance with the License.
 *   You may obtain a copy of the License at
 *
 *       http://www.apache.org/licenses/LICENSE-2.0
 *
 *   Unless required by applicable law or agreed to in writing, software
 *   distributed under the License is distributed on an "AS IS" BASIS,
 *   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *   See the License for the specific language governing permissions and
 *   limitations under the License.
 */

/*
 * APIS-1181: "12:30:00 AM" bound as a string (CCI_A_TYPE_STR) must become 00:30:00, as the
 * server reads it. Before the fix get_pm_offset() handled PM only and kept the hour 12.
 *
 *   win\build.bat test             (Windows)
 *   win/test/run_test.sh -n time_am_pm_test   (Linux)
 *
 * The server comes from cci_test.conf, or from the file given as the first argument.
 * Exit status is 0 only when every check passed.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cas_cci.h"

#define MAX_VALUE_LEN   256
#define MAX_LINE_LEN    1024

typedef struct
{
  char host[MAX_VALUE_LEN];
  int port;
  char database[MAX_VALUE_LEN];
  char user[MAX_VALUE_LEN];
  char password[MAX_VALUE_LEN];
} TEST_CONFIG;

static TEST_CONFIG config;
static int check_no = 0;
static int failed_checks = 0;

static void
trim (char *s)
{
  char *start = s;
  size_t len;

  while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n')
    {
      start++;
    }
  if (start != s)
    {
      memmove (s, start, strlen (start) + 1);
    }

  len = strlen (s);
  while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
    {
      s[--len] = '\0';
    }
}

static void
copy_value (char *dst, const char *src)
{
  strncpy (dst, src, MAX_VALUE_LEN - 1);
  dst[MAX_VALUE_LEN - 1] = '\0';
}

/* Same format as basic_test.c: key = value lines, # comments, unknown keys skipped. */
static int
load_config (const char *path)
{
  FILE *fp;
  char line[MAX_LINE_LEN];

  fp = fopen (path, "r");
  if (fp == NULL)
    {
      fprintf (stderr, "ERROR: cannot open the config file [%s].\n", path);
      return -1;
    }

  while (fgets (line, sizeof (line), fp) != NULL)
    {
      char *comment = strchr (line, '#');
      char *sep;

      if (comment != NULL)
	{
	  *comment = '\0';
	}
      sep = strchr (line, '=');
      if (sep == NULL)
	{
	  continue;
	}
      *sep = '\0';
      trim (line);
      trim (sep + 1);

      if (strcmp (line, "host") == 0)
	{
	  copy_value (config.host, sep + 1);
	}
      else if (strcmp (line, "port") == 0)
	{
	  config.port = atoi (sep + 1);
	}
      else if (strcmp (line, "database") == 0)
	{
	  copy_value (config.database, sep + 1);
	}
      else if (strcmp (line, "user") == 0)
	{
	  copy_value (config.user, sep + 1);
	}
      else if (strcmp (line, "password") == 0)
	{
	  copy_value (config.password, sep + 1);
	}
    }
  fclose (fp);

  if (config.host[0] == '\0' || config.port <= 0 || config.database[0] == '\0' || config.user[0] == '\0')
    {
      fprintf (stderr, "ERROR: host, port, database and user are all needed in %s.\n", path);
      return -1;
    }
  return 0;
}

static void
report_error (const char *what, int code, T_CCI_ERROR * err)
{
  failed_checks++;
  printf ("  FAIL %s: cci error %d", what, code);
  if (err != NULL && err->err_msg[0] != '\0')
    {
      printf (", server %d %s", err->err_code, err->err_msg);
    }
  printf ("\n");
}

static void
check_str (const char *column, const char *actual, const char *expected)
{
  check_no++;
  if (actual != NULL && strcmp (actual, expected) == 0)
    {
      printf ("  %d) %-12s OK   [%s]\n", check_no, column, actual);
    }
  else
    {
      failed_checks++;
      printf ("  %d) %-12s FAIL [%s], expected [%s]\n", check_no, column, actual == NULL ? "(null)" : actual, expected);
    }
}

int
main (int argc, char *argv[])
{
  /* The string to bind, then the time it has to become. */
  static const char *cases[][2] = {
    {"12:30:00 AM", "00:30:00"},
    {"12:30:00 PM", "12:30:00"},
    {"1:30:00 PM", "13:30:00"},
    {"1:30:00 AM", "01:30:00"},
  };
  const int n_cases = (int) (sizeof (cases) / sizeof (cases[0]));
  const char *config_path = "cci_test.conf";
  T_CCI_ERROR err;
  int con, req, res, i;

  if (argc > 1)
    {
      config_path = argv[1];
    }

  memset (&config, 0, sizeof (config));
  memset (&err, 0, sizeof (err));
  if (load_config (config_path) < 0)
    {
      return 1;
    }

  printf ("==========================================================\n");
  printf (" A time bound as a string with AM or PM\n");
  printf (" server       : %s:%d/%s\n", config.host, config.port, config.database);
  printf ("==========================================================\n");

  con = cci_connect_ex (config.host, config.port, config.database, config.user, config.password, &err);
  if (con < 0)
    {
      report_error ("connect", con, &err);
      return 1;
    }
  cci_set_autocommit (con, CCI_AUTOCOMMIT_TRUE);

  for (i = 0; i < n_cases; i++)
    {
      char *value = NULL;
      int ind = 0;

      req = cci_prepare (con, "SELECT CAST(? AS TIME) FROM db_root", 0, &err);
      if (req < 0)
	{
	  report_error ("prepare", req, &err);
	  goto end;
	}

      res = cci_bind_param (req, 1, CCI_A_TYPE_STR, (void *) cases[i][0], CCI_U_TYPE_TIME, 0);
      if (res >= 0)
	{
	  res = cci_execute (req, 0, 0, &err);
	}
      if (res >= 0)
	{
	  res = cci_cursor (req, 1, CCI_CURSOR_FIRST, &err);
	}
      if (res >= 0)
	{
	  res = cci_fetch (req, &err);
	}
      if (res >= 0)
	{
	  res = cci_get_data (req, 1, CCI_A_TYPE_STR, &value, &ind);
	}

      if (res < 0)
	{
	  report_error (cases[i][0], res, &err);
	}
      else
	{
	  check_str (cases[i][0], ind < 0 ? NULL : value, cases[i][1]);
	}
      cci_close_req_handle (req);
    }
end:
  cci_disconnect (con, &err);

  printf ("\n");
  if (failed_checks == 0)
    {
      printf ("All %d checks passed.\n", check_no);
      return 0;
    }
  printf ("%d check(s) failed.\n", failed_checks);
  return 1;
}
