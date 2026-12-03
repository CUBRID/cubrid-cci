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
 * APIS-1143 (C3): cci_execute() refuses a statement whose parameters are not all bound, with
 * CCI_ER_NOT_BIND (-20011), as JDBC refuses it with -21007. A parameter left unbound used to go
 * to the server as NULL. A parameter registered as OUT with cci_register_out_param() counts as
 * bound. There is no exception by statement type: a '?' in the body of CREATE PROCEDURE is
 * counted by the CAS as a parameter too, so that statement gets -20011 as well.
 *
 * Checks:
 *   - SELECT ? with nothing bound                 -> -20011, message "Not all the parameters are bound"
 *   - SELECT ?, ? with only the first bound       -> -20011
 *   - the same handle after binding both          -> success, values come back
 *   - CREATE PROCEDURE with '?' in its body        -> -20011
 *   - CALL p(?) with the parameter registered OUT -> success
 *   - a value cci_bind_param() could not convert ('abc' as BIGINT, -20008) leaves the parameter
 *     unbound: SELECT ?                                                        -> -20011
 *   - the same after a value bound with CCI_BIND_PTR: the earlier value does not go either -> -20011
 *   - the same handle after binding a value that converts                     -> success, the value
 *   - the same after that value, bound by copy, not CCI_BIND_PTR                -> -20011
 *   - a string that is no date ('2020-13-45x' as DATE, -20008)                  -> -20011
 *   - SELECT ?, ? with the first bound and the bind of the second failed        -> -20011
 *   - the same handle after binding NULL to the second                          -> success, 5 and NULL
 *
 *   win\build.bat test                          (Windows)
 *   win/test/run_test.sh -n not_bind_test       (Linux)
 *
 * The server comes from cci_test.conf, or from the file given as the first argument.
 * Exit status is 0 only when every check passed.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cas_cci.h"

#define TEST_TABLE      "cci_test_not_bind"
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
  printf ("  %d) %-50s %s %s\n", check_no, what, ok ? "OK  " : "FAIL", detail);
}

/* Prepares sql, binds the first n_bind parameters to the integers in values, executes it and
 * returns what cci_execute() returned. err gets the error. */
static int
prepare_bind_execute (int con, const char *sql, char flag, int n_bind, const int *values, T_CCI_ERROR * err,
		      int *req_out)
{
  int req, res, i;

  req = cci_prepare (con, (char *) sql, flag, err);
  if (req < 0)
    {
      return req;
    }
  for (i = 0; i < n_bind; i++)
    {
      res = cci_bind_param (req, i + 1, CCI_A_TYPE_INT, (void *) &values[i], CCI_U_TYPE_INT, 0);
      if (res < 0)
	{
	  cci_close_req_handle (req);
	  return res;
	}
    }
  res = cci_execute (req, 0, 0, err);
  if (req_out != NULL)
    {
      *req_out = req;
    }
  else
    {
      cci_close_req_handle (req);
    }
  return res;
}

static void
expect_not_bind (const char *what, int res, T_CCI_ERROR * err)
{
  static const char msg[] = "Not all the parameters are bound";	/* the CAS INFO part follows it */
  char detail[sizeof (err->err_msg) + 32];

  snprintf (detail, sizeof (detail), "got %d [%s]", res, err->err_msg);
  check (what, res == CCI_ER_NOT_BIND && err->err_code == CCI_ER_NOT_BIND
	 && strncmp (err->err_msg, msg, sizeof (msg) - 1) == 0, detail);
}

int
main (int argc, char *argv[])
{
  static const int one[] = { 7 };
  static const int two[] = { 7, 8 };
  const char *config_path = "cci_test.conf";
  T_CCI_ERROR err;
  char detail[sizeof (err.err_msg) + 64];
  int con, req = -1, res, ind = 0, v1 = 0, v2 = 0;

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
  printf (" cci_execute refuses unbound parameters (CCI_ER_NOT_BIND)\n");
  printf (" server       : %s:%d/%s\n", config.host, config.port, config.database);
  printf ("==========================================================\n");

  con = cci_connect_ex (config.host, config.port, config.database, config.user, config.password, &err);
  if (con < 0)
    {
      report_error ("connect", con, &err);
      return 1;
    }
  cci_set_autocommit (con, CCI_AUTOCOMMIT_TRUE);

  /* 1. nothing bound */
  memset (&err, 0, sizeof (err));
  res = prepare_bind_execute (con, "SELECT ? FROM db_root", 0, 0, NULL, &err, NULL);
  expect_not_bind ("SELECT ? with nothing bound", res, &err);

  /* 2. one of two bound, then 3. both bound on the same handle */
  memset (&err, 0, sizeof (err));
  res = prepare_bind_execute (con, "SELECT ?, ? FROM db_root", 0, 1, one, &err, &req);
  expect_not_bind ("SELECT ?, ? with only the first bound", res, &err);
  if (req >= 0)
    {
      memset (&err, 0, sizeof (err));
      cci_bind_param (req, 2, CCI_A_TYPE_INT, (void *) &two[1], CCI_U_TYPE_INT, 0);
      res = cci_execute (req, 0, 0, &err);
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
	  cci_get_data (req, 1, CCI_A_TYPE_INT, &v1, &ind);
	  cci_get_data (req, 2, CCI_A_TYPE_INT, &v2, &ind);
	}
      snprintf (detail, sizeof (detail), "got %d, values %d %d", res, v1, v2);
      check ("the same handle after binding both", res >= 0 && v1 == 7 && v2 == 8, detail);
      cci_close_req_handle (req);
    }

  /* 4. '?' in the body of a stored procedure */
  memset (&err, 0, sizeof (err));
  res = prepare_bind_execute (con, "CREATE OR REPLACE PROCEDURE " TEST_TABLE "_p AS n INT; BEGIN "
			      "SELECT 1 INTO n FROM db_root WHERE 1 = ?; END;", 0, 0, NULL, &err, NULL);
  expect_not_bind ("CREATE PROCEDURE with '?' in its body", res, &err);

  /* 5. an OUT parameter counts as bound */
  memset (&err, 0, sizeof (err));
  res = exec_sql (con, "CREATE OR REPLACE PROCEDURE " TEST_TABLE "_out (o OUT INT) AS BEGIN o := 9; END;", &err);
  if (res < 0)
    {
      report_error ("create the OUT procedure", res, &err);
    }
  else
    {
      v1 = 0;
      req = cci_prepare (con, (char *) "CALL " TEST_TABLE "_out (?)", CCI_PREPARE_CALL, &err);
      res = req;
      if (req >= 0)
	{
	  res = cci_register_out_param (req, 1);
	}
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
	  res = cci_get_data (req, 1, CCI_A_TYPE_INT, &v1, &ind);
	}
      snprintf (detail, sizeof (detail), "got %d [%s], OUT value %d", res, err.err_msg, v1);
      check ("CALL p(?) with the parameter registered OUT", res >= 0 && v1 == 9, detail);
      if (req >= 0)
	{
	  cci_close_req_handle (req);
	}
      exec_sql (con, "DROP PROCEDURE " TEST_TABLE "_out", &err);
    }

  /* 6. a value that could not be converted is not bound */
  memset (&err, 0, sizeof (err));
  req = cci_prepare (con, (char *) "SELECT ? FROM db_root", 0, &err);
  if (req < 0)
    {
      report_error ("prepare", req, &err);
    }
  else
    {
      static char kept[] = "7";
      char *str = NULL;

      res = cci_bind_param (req, 1, CCI_A_TYPE_STR, (void *) "abc", CCI_U_TYPE_BIGINT, 0);
      snprintf (detail, sizeof (detail), "bind gave %d", res);
      check ("bind 'abc' as BIGINT fails", res == CCI_ER_TYPE_CONVERSION, detail);
      memset (&err, 0, sizeof (err));
      res = cci_execute (req, 0, 0, &err);
      expect_not_bind ("SELECT ? after a bind that failed", res, &err);

      /* 7. an earlier CCI_BIND_PTR value is not kept for the bind that failed */
      cci_bind_param (req, 1, CCI_A_TYPE_STR, kept, CCI_U_TYPE_STRING, CCI_BIND_PTR);
      cci_bind_param (req, 1, CCI_A_TYPE_STR, (void *) "x7", CCI_U_TYPE_BIGINT, 0);
      memset (&err, 0, sizeof (err));
      res = cci_execute (req, 0, 0, &err);
      expect_not_bind ("a failed bind after a CCI_BIND_PTR value", res, &err);

      /* 8. bound again with a value that converts */
      cci_bind_param (req, 1, CCI_A_TYPE_STR, (void *) "66", CCI_U_TYPE_BIGINT, 0);
      memset (&err, 0, sizeof (err));
      res = cci_execute (req, 0, 0, &err);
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
	  res = cci_get_data (req, 1, CCI_A_TYPE_STR, &str, &ind);
	}
      snprintf (detail, sizeof (detail), "got %d [%s], value %s", res, err.err_msg, str != NULL ? str : "(null)");
      check ("the same handle bound again with '66'", res >= 0 && str != NULL && strcmp (str, "66") == 0, detail);

      /* 9. a failed bind after a value bound by copy: the earlier value does not go either */
      cci_bind_param (req, 1, CCI_A_TYPE_STR, (void *) "x7", CCI_U_TYPE_BIGINT, 0);
      memset (&err, 0, sizeof (err));
      res = cci_execute (req, 0, 0, &err);
      expect_not_bind ("a failed bind after a value bound by copy", res, &err);

      /* 10. another conversion: a string that is no date, as DATE */
      res = cci_bind_param (req, 1, CCI_A_TYPE_STR, (void *) "2020-13-45x", CCI_U_TYPE_DATE, 0);
      memset (&err, 0, sizeof (err));
      if (res == CCI_ER_TYPE_CONVERSION)
	{
	  res = cci_execute (req, 0, 0, &err);
	  expect_not_bind ("SELECT ? after a DATE bind that failed", res, &err);
	}
      else
	{
	  snprintf (detail, sizeof (detail), "bind gave %d", res);
	  check ("bind '2020-13-45x' as DATE fails", 0, detail);
	}
      cci_close_req_handle (req);
    }

  /* 11. a failed bind among parameters that are bound, then 12. NULL bound in its place */
  memset (&err, 0, sizeof (err));
  req = cci_prepare (con, (char *) "SELECT ?, ? FROM db_root", 0, &err);
  if (req < 0)
    {
      report_error ("prepare", req, &err);
    }
  else
    {
      int ind2 = 0;

      v1 = 5;
      cci_bind_param (req, 1, CCI_A_TYPE_INT, (void *) &v1, CCI_U_TYPE_INT, 0);
      cci_bind_param (req, 2, CCI_A_TYPE_STR, (void *) "abc", CCI_U_TYPE_INT, 0);
      memset (&err, 0, sizeof (err));
      res = cci_execute (req, 0, 0, &err);
      expect_not_bind ("SELECT ?, ? with the bind of the second failed", res, &err);

      v1 = 0;
      cci_bind_param (req, 2, CCI_A_TYPE_STR, NULL, CCI_U_TYPE_NULL, 0);
      memset (&err, 0, sizeof (err));
      res = cci_execute (req, 0, 0, &err);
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
	  cci_get_data (req, 1, CCI_A_TYPE_INT, &v1, &ind);
	  res = cci_get_data (req, 2, CCI_A_TYPE_INT, &v2, &ind2);
	}
      snprintf (detail, sizeof (detail), "got %d [%s], values %d, indicator %d", res, err.err_msg, v1, ind2);
      check ("the same handle after binding NULL to the second", res >= 0 && v1 == 5 && ind2 == -1, detail);
      cci_close_req_handle (req);
    }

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
