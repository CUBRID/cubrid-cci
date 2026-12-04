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
 * APIS-1143 (C4): a BIT can be read as CCI_A_TYPE_INT. CUBRID has no BOOLEAN, so an application
 * keeps a boolean in a BIT(8), and JDBC reads a BIT(8) as java.lang.Boolean: true when the first
 * byte is not 0. cci_get_data() and cci_set_get() gave CCI_ER_TYPE_CONVERSION for a BIT read as
 * an int; they now give 1 when the first byte is not 0 and 0 when it is 0 or the BIT is empty.
 * CCI_A_TYPE_STR and CCI_A_TYPE_BIT are unchanged.
 *
 * Checks, row by row of a BIT(8) column: B'0011' -> 1 / "30", X'00' -> 0 / "00", X'FF' -> 1 / "FF",
 * NULL -> indicator -1; a BIT VARYING B'' -> 0 / ""; X'0001' in a BIT(16) -> 0 (only the first byte counts);
 * and a BIT(8) element of a collection read with cci_set_get() -> 1.
 *
 *   win\build.bat test                          (Windows)
 *   win/test/run_test.sh -n bit_int_test        (Linux)
 *
 * The server comes from cci_test.conf, or from the file given as the first argument.
 * Exit status is 0 only when every check passed.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cas_cci.h"

#define TEST_TABLE      "cci_test_bit_int"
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

static int
exec_sql (int con, const char *sql, T_CCI_ERROR * err)
{
  int req;
  int res;

  req = cci_prepare (con, (char *) sql, 0, err);
  if (req < 0)
    {
      return req;
    }
  res = cci_execute (req, 0, 0, err);
  cci_close_req_handle (req);
  return res;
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
check (const char *what, int ok, const char *detail)
{
  check_no++;
  if (!ok)
    {
      failed_checks++;
    }
  printf ("  %d) %-44s %s %s\n", check_no, what, ok ? "OK  " : "FAIL", detail);
}

/* Reads column col of the current row as an int and as a string; exp_ind -1 means NULL. */
static void
check_column (int req, int col, const char *what, int exp_ind, int exp_int, const char *exp_str)
{
  char detail[256];
  char *str = NULL;
  int v = -99, ind = 0, ind_s = 0, res, res_s;

  res = cci_get_data (req, col, CCI_A_TYPE_INT, &v, &ind);
  res_s = cci_get_data (req, col, CCI_A_TYPE_STR, &str, &ind_s);
  snprintf (detail, sizeof (detail), "int: res %d ind %d value %d / str: [%s]", res, ind, v,
	    ind_s < 0 || str == NULL ? "(null)" : str);
  if (exp_ind < 0)
    {
      check (what, res >= 0 && ind == -1 && res_s >= 0 && ind_s == -1, detail);
    }
  else
    {
      check (what, res >= 0 && ind >= 0 && v == exp_int && res_s >= 0 && ind_s >= 0 && str != NULL
	     && strcmp (str, exp_str) == 0, detail);
    }
}

int
main (int argc, char *argv[])
{
  static const int exp_ind[] = { 0, 0, 0, -1 };
  static const int exp_int[] = { 1, 0, 1, 0 };
  static const char *const exp_str[] = { "30", "00", "FF", NULL };
  const char *config_path = "cci_test.conf";
  T_CCI_ERROR err;
  T_CCI_SET set = NULL;
  char what[64], detail[128];
  int con, req, res, row, v = -99, ind = 0;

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
  printf (" A BIT read as CCI_A_TYPE_INT (first byte != 0)\n");
  printf (" server       : %s:%d/%s\n", config.host, config.port, config.database);
  printf ("==========================================================\n");

  con = cci_connect_ex (config.host, config.port, config.database, config.user, config.password, &err);
  if (con < 0)
    {
      report_error ("connect", con, &err);
      return 1;
    }
  cci_set_autocommit (con, CCI_AUTOCOMMIT_TRUE);

  fprintf (stderr, "WARNING: %s.%s will be dropped and created again.\n", config.database, TEST_TABLE);
  exec_sql (con, "DROP TABLE IF EXISTS " TEST_TABLE, &err);
  res = exec_sql (con, "CREATE TABLE " TEST_TABLE " (id INT PRIMARY KEY, b8 BIT(8), vb BIT VARYING(16), b16 BIT(16))",
		  &err);
  if (res >= 0)
    {
      res = exec_sql (con, "INSERT INTO " TEST_TABLE " VALUES (1, B'0011', B'', X'0001'), (2, X'00', NULL, NULL),"
		      " (3, X'FF', NULL, NULL), (4, NULL, NULL, NULL)", &err);
    }
  if (res < 0)
    {
      report_error ("create the table", res, &err);
      goto end;
    }

  printf ("\n  SELECT b8, vb, b16 ORDER BY id\n");
  req = cci_prepare (con, (char *) "SELECT b8, vb, b16 FROM " TEST_TABLE " ORDER BY id", 0, &err);
  res = req < 0 ? req : cci_execute (req, 0, 0, &err);
  for (row = 0; res >= 0 && row < 4; row++)
    {
      res = cci_cursor (req, 1, row == 0 ? CCI_CURSOR_FIRST : CCI_CURSOR_CURRENT, &err);
      if (res >= 0)
	{
	  res = cci_fetch (req, &err);
	}
      if (res < 0)
	{
	  break;
	}
      snprintf (what, sizeof (what), "row %d BIT(8)", row + 1);
      check_column (req, 1, what, exp_ind[row], exp_int[row], exp_str[row]);
      if (row == 0)
	{
	  check_column (req, 2, "row 1 BIT VARYING B''", 0, 0, "");
	  check_column (req, 3, "row 1 BIT(16) X'0001' (first byte)", 0, 0, "0001");
	}
    }
  if (res < 0)
    {
      report_error ("select", res, &err);
    }
  if (req >= 0)
    {
      cci_close_req_handle (req);
    }

  printf ("\n  SELECT SEQUENCE{b8} WHERE id = 1\n");
  req = cci_prepare (con, (char *) "SELECT SEQUENCE{b8} FROM " TEST_TABLE " WHERE id = 1", 0, &err);
  res = req < 0 ? req : cci_execute (req, 0, 0, &err);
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
      res = cci_get_data (req, 1, CCI_A_TYPE_SET, &set, &ind);
    }
  if (res >= 0 && set != NULL)
    {
      res = cci_set_get (set, 1, CCI_A_TYPE_INT, &v, &ind);
      snprintf (detail, sizeof (detail), "res %d ind %d value %d", res, ind, v);
      check ("element 1 as CCI_A_TYPE_INT", res >= 0 && ind == 0 && v == 1, detail);
      cci_set_free (set);
    }
  else
    {
      report_error ("read the collection", res, &err);
    }
  if (req >= 0)
    {
      cci_close_req_handle (req);
    }

  exec_sql (con, "DROP TABLE IF EXISTS " TEST_TABLE, &err);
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
