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
 * APIS-1143: cci_get_data_type() gives the type of the value at a column of the current row.
 * A column of a CALL, and one made of host variables, has no type in the result info
 * (CCI_U_TYPE_NULL): the CAS sends the type in front of every value. cci_get_data() read it but
 * kept it, so a client could only take the value as a string; JDBC builds a Float, a Double or a
 * Timestamp from it.
 *
 * Checks:
 *   - a column with a type in the result info         -> that type (DOUBLE), NULL for a NULL value
 *   - DATETIMELTZ, JSON and collection columns          -> the basic CCI_U_TYPE_* (32, 34, SET, MULTISET,
 *                                                         SEQUENCE), not the encoding of the result info
 *   - CALL f() as a statement, f returning FLOAT       -> result info NULL, value FLOAT
 *   - ? = CALL of a function returning FLOAT, DATETIME -> FLOAT, DATETIME
 *   - column 0 and 3, a NULL type pointer               -> CCI_ER_COLUMN_INDEX, CCI_ER_INVALID_ARGS
 *
 *   win/test/run_test.sh -n data_type_test      (Linux)
 *
 * The server comes from cci_test.conf, or from the file given as the first argument.
 * Exit status is 0 only when every check passed.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cas_cci.h"

#define TEST_FUNC_FLOAT     "cci_test_data_type_f"
#define TEST_FUNC_DATETIME  "cci_test_data_type_dt"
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
check_int (const char *what, int actual, int expected)
{
  check_no++;
  printf ("  %d) %-44s %s %d", check_no, what, actual == expected ? "OK  " : "FAIL", actual);
  if (actual != expected)
    {
      failed_checks++;
      printf (", expected %d", expected);
    }
  printf ("\n");
}

/* Prepares, binds the INT values (NULL: none), executes and fetches the first row. */
static int
open_row (int con, const char *sql, char flag, int n_ints, const int *ints, int n_outs, T_CCI_ERROR * err)
{
  int req, res, i;

  printf ("\n  %s\n", sql);
  req = cci_prepare (con, (char *) sql, flag, err);
  if (req < 0)
    {
      report_error ("prepare", req, err);
      return -1;
    }
  for (i = 0; i < n_outs; i++)
    {
      cci_register_out_param (req, i + 1);
    }
  for (i = 0; i < n_ints; i++)
    {
      int v = ints[i];
      cci_bind_param (req, n_outs + i + 1, CCI_A_TYPE_INT, &v, CCI_U_TYPE_INT, CCI_BIND_PTR);
    }
  res = cci_execute (req, 0, 0, err);
  if (res >= 0)
    {
      res = cci_cursor (req, 1, flag == CCI_PREPARE_CALL ? CCI_CURSOR_CURRENT : CCI_CURSOR_FIRST, err);
    }
  if (res >= 0)
    {
      res = cci_fetch (req, err);
    }
  if (res < 0)
    {
      report_error ("execute", res, err);
      cci_close_req_handle (req);
      return -1;
    }
  return req;
}

static void
check_type (int req, int col, const char *what, int expected)
{
  T_CCI_U_TYPE type = (T_CCI_U_TYPE) - 1;
  int res = cci_get_data_type (req, col, &type);

  if (res < 0)
    {
      report_error (what, res, NULL);
      return;
    }
  check_int (what, (int) type, expected);
}

int
main (int argc, char *argv[])
{
  const char *config_path = "cci_test.conf";
  T_CCI_ERROR err;
  T_CCI_SQLX_CMD cmd;
  T_CCI_COL_INFO *info;
  T_CCI_U_TYPE type;
  int con, req, res, n;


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
  printf (" cci_get_data_type: the type of a value\n");
  printf (" server       : %s:%d/%s\n", config.host, config.port, config.database);
  printf ("==========================================================\n");

  con = cci_connect_ex (config.host, config.port, config.database, config.user, config.password, &err);
  if (con < 0)
    {
      report_error ("connect", con, &err);
      return 1;
    }
  cci_set_autocommit (con, CCI_AUTOCOMMIT_TRUE);

  /* a column whose result info holds its type */
  req = open_row (con, "SELECT CAST(1.5 AS DOUBLE), CAST(NULL AS INT) FROM db_root", 0, 0, NULL, 0, &err);
  if (req >= 0)
    {
      check_type (req, 1, "column 1, DOUBLE", CCI_U_TYPE_DOUBLE);
      check_type (req, 2, "column 2, a NULL", CCI_U_TYPE_NULL);
      check_int ("column 0", cci_get_data_type (req, 0, &type), CCI_ER_COLUMN_INDEX);
      check_int ("column 3", cci_get_data_type (req, 3, &type), CCI_ER_COLUMN_INDEX);
      check_int ("a NULL type pointer", cci_get_data_type (req, 1, NULL), CCI_ER_INVALID_ARGS);
      cci_close_req_handle (req);
    }

  /*
   * types above 31 and collections: the result info encodes them with bit 7 and the collection bits
   * (DATETIMELTZ is 128 there), while cci_get_data_type() gives the CCI_U_TYPE_* value, as cci_get_data() reads it
   */
  req = open_row (con, "SELECT CAST(DATETIME'2004-12-12 01:01:01.000' AS DATETIMELTZ), CAST('{\"a\":1}' AS JSON), "
		  "CAST({1, 2} AS SET OF INT), CAST({1, 2} AS MULTISET OF INT), CAST({1, 2} AS SEQUENCE OF INT) FROM db_root",
		  0, 0, NULL, 0, &err);
  if (req >= 0)
    {
      check_type (req, 1, "column 1, DATETIMELTZ", CCI_U_TYPE_DATETIMELTZ);
      check_type (req, 2, "column 2, JSON", CCI_U_TYPE_JSON);
      check_type (req, 3, "column 3, SET OF INT", CCI_U_TYPE_SET);
      check_type (req, 4, "column 4, MULTISET OF INT", CCI_U_TYPE_MULTISET);
      check_type (req, 5, "column 5, SEQUENCE OF INT", CCI_U_TYPE_SEQUENCE);
      cci_close_req_handle (req);
    }

  /* the return value of a CALL */
  fprintf (stderr, "WARNING: the functions %s and %s will be dropped and created again.\n", TEST_FUNC_FLOAT,
	   TEST_FUNC_DATETIME);
  res = exec_sql (con, "CREATE OR REPLACE FUNCTION " TEST_FUNC_FLOAT "() RETURN FLOAT AS BEGIN RETURN 11; END;", &err);
  if (res >= 0)
    {
      res = exec_sql (con, "CREATE OR REPLACE FUNCTION " TEST_FUNC_DATETIME "() RETURN DATETIME AS BEGIN "
		      "RETURN DATETIME'2004-12-12 01:01:01.000'; END;", &err);
    }
  if (res < 0)
    {
      report_error ("create the functions", res, &err);
      goto drop;
    }

  /* a CALL run as a statement: one column, with no type in the result info */
  req = open_row (con, "CALL " TEST_FUNC_FLOAT "()", 0, 0, NULL, 0, &err);
  if (req >= 0)
    {
      info = cci_get_result_info (req, &cmd, &n);
      check_int ("result info type of column 1", info == NULL ? -1 : CCI_GET_RESULT_INFO_TYPE (info, 1),
		 CCI_U_TYPE_NULL);
      check_type (req, 1, "column 1, the FLOAT returned", CCI_U_TYPE_FLOAT);
      cci_close_req_handle (req);
    }

  /* the return value of a CALL prepared as a call, read as its OUT parameter */
  req = open_row (con, "? = CALL " TEST_FUNC_FLOAT "()", CCI_PREPARE_CALL, 0, NULL, 1, &err);
  if (req >= 0)
    {
      check_type (req, 1, "the return value, FLOAT", CCI_U_TYPE_FLOAT);
      cci_close_req_handle (req);
    }
  req = open_row (con, "? = CALL " TEST_FUNC_DATETIME "()", CCI_PREPARE_CALL, 0, NULL, 1, &err);
  if (req >= 0)
    {
      check_type (req, 1, "the return value, DATETIME", CCI_U_TYPE_DATETIME);
      cci_close_req_handle (req);
    }

drop:
  exec_sql (con, "DROP FUNCTION IF EXISTS " TEST_FUNC_FLOAT, &err);
  exec_sql (con, "DROP FUNCTION IF EXISTS " TEST_FUNC_DATETIME, &err);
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
