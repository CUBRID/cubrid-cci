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
 * APIS-1143: cci_get_query_plan() for a statement with host variables executed with
 * CCI_EXEC_QUERY_INFO and without CCI_EXEC_QUERY_ALL sends the server handle alone, to get the plan
 * of that execution, as the JDBC driver does. For any other statement it sends the text with the
 * handle, as before.
 *
 * Checks (each statement holds a number of this run, so that no plan comes from the plan cache):
 *   - SELECT ? + n, executed with CCI_EXEC_QUERY_INFO                    -> a plan ("Query plan:")
 *   - SELECT n, executed without CCI_EXEC_QUERY_INFO                     -> a plan, from the text
 *   - SELECT n, executed with CCI_EXEC_QUERY_INFO                        -> a plan, from the text
 *   - SELECT n, executed with CCI_EXEC_QUERY_ALL | CCI_EXEC_QUERY_INFO   -> a plan, from the text
 *
 *   win/test/run_test.sh -n query_plan_test     (Linux)
 *
 * The server comes from cci_test.conf, or from the file given as the first argument.
 * Exit status is 0 only when every check passed.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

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

/* Prepares sql, binds the INT values, executes it with flag and gives the plan the CCI returns. */
static void
check_plan (int con, const char *sql, int n_ints, const int *ints, char flag, const char *what)
{
  T_CCI_ERROR err;
  char *plan = NULL;
  int req, res, i, ok;

  memset (&err, 0, sizeof (err));
  printf ("\n  %s\n", sql);
  req = cci_prepare (con, (char *) sql, 0, &err);
  if (req < 0)
    {
      report_error ("prepare", req, &err);
      return;
    }
  for (i = 0; i < n_ints; i++)
    {
      int v = ints[i];
      cci_bind_param (req, i + 1, CCI_A_TYPE_INT, &v, CCI_U_TYPE_INT, CCI_BIND_PTR);
    }
  res = cci_execute (req, flag, 0, &err);
  if (res < 0)
    {
      report_error ("execute", res, &err);
      cci_close_req_handle (req);
      return;
    }
  res = cci_get_query_plan (req, &plan);
  if (res < 0)
    {
      report_error ("cci_get_query_plan", res, &err);
      cci_close_req_handle (req);
      return;
    }

  check_no++;
  ok = (plan != NULL && strstr (plan, "Query plan:") != NULL);
  printf ("  %d) %-44s %s %d bytes\n", check_no, what, ok ? "OK  " : "FAIL", plan == NULL ? -1 : (int) strlen (plan));
  if (!ok)
    {
      failed_checks++;
    }
  cci_query_info_free (plan);
  cci_close_req_handle (req);
}

int
main (int argc, char *argv[])
{
  static const int one[] = { 1 };
  const char *config_path = "cci_test.conf";
  T_CCI_ERROR err;
  char sql[256];
  long n = (long) time (NULL) * 100000L + (long) getpid () % 100000L;
  int con;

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
  printf (" cci_get_query_plan: the plan of a statement with host variables\n");
  printf (" server       : %s:%d/%s\n", config.host, config.port, config.database);
  printf ("==========================================================\n");

  con = cci_connect_ex (config.host, config.port, config.database, config.user, config.password, &err);
  if (con < 0)
    {
      report_error ("connect", con, &err);
      return 1;
    }
  cci_set_autocommit (con, CCI_AUTOCOMMIT_TRUE);

  snprintf (sql, sizeof (sql), "SELECT ? + %ld FROM db_root", n);
  check_plan (con, sql, 1, one, CCI_EXEC_QUERY_INFO, "host variable, CCI_EXEC_QUERY_INFO");

  snprintf (sql, sizeof (sql), "SELECT %ld FROM db_root", n + 1);
  check_plan (con, sql, 0, NULL, 0, "no host variable, no CCI_EXEC_QUERY_INFO");

  /* the handle keeps no plan for these two: the text has to go, as before */
  snprintf (sql, sizeof (sql), "SELECT %ld FROM db_root", n + 2);
  check_plan (con, sql, 0, NULL, CCI_EXEC_QUERY_INFO, "no host variable, CCI_EXEC_QUERY_INFO");

  snprintf (sql, sizeof (sql), "SELECT %ld FROM db_root", n + 3);
  check_plan (con, sql, 0, NULL, CCI_EXEC_QUERY_ALL | CCI_EXEC_QUERY_INFO, "no host variable, QUERY_ALL|QUERY_INFO");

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
