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
 * APIS-1143: an empty BIT VARYING (B'') is a value, not NULL. The CAS sends it with
 * a size of 0 and sends NULL with -1, but cci_get_data() and cci_set_get() took every
 * size <= 0 for NULL and gave indicator -1 for both. JDBC and csql tell them apart.
 *
 * Checks, for each of CCI_A_TYPE_STR and CCI_A_TYPE_BIT:
 *   - B''                     -> indicator 0, ""  / size 0
 *   - NULL                    -> indicator -1
 *   - B'1010'                 -> indicator 2, "A0" / size 1
 *   - CAST('' AS BIT VARYING) -> indicator 0, ""
 *   - B'' as an element of a collection -> cci_set_get indicator 0, ""
 *   - a set made by cci_set_make of B'', NULL and B'1010', with no server
 *                             -> cci_set_get gives them back: "", NULL, "A0"
 *   - B'' and NULL bound by cci_bind_param, alone and in a set
 *                             -> stored as B'' and NULL
 *
 *   win\build.bat test                          (Windows)
 *   win/test/run_test.sh -n empty_bit_test      (Linux)
 *
 * The server comes from cci_test.conf, or from the file given as the first argument.
 * Exit status is 0 only when every check passed.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cas_cci.h"

#define TEST_TABLE      "cci_test_empty_bit"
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

/* expected == NULL means the value has to come back as NULL (indicator -1). */
static void
check_value (const char *what, int ind, const char *actual, const char *expected)
{
  int ok;

  check_no++;
  if (expected == NULL)
    {
      ok = (ind == -1);
    }
  else
    {
      ok = (ind >= 0 && actual != NULL && strcmp (actual, expected) == 0);
    }

  printf ("  %d) %-34s %s ind=%d value=[%s]", check_no, what, ok ? "OK  " : "FAIL", ind,
	  ind < 0 || actual == NULL ? "(null)" : actual);
  if (!ok)
    {
      failed_checks++;
      printf (", expected %s[%s]", expected == NULL ? "NULL " : "", expected == NULL ? "" : expected);
    }
  printf ("\n");
}

/*
 * Runs a one-column query whose rows are read in order. strs[i] is the string row i has
 * to give (NULL for a NULL row) and sizes[i] the byte count CCI_A_TYPE_BIT has to give.
 */
static void
check_query (int con, const char *sql, int n_rows, const char *const *strs, const int *sizes)
{
  T_CCI_ERROR err;
  int req, res, row;

  memset (&err, 0, sizeof (err));
  printf ("\n  %s\n", sql);

  req = cci_prepare (con, (char *) sql, 0, &err);
  if (req < 0)
    {
      report_error ("prepare", req, &err);
      return;
    }
  res = cci_execute (req, 0, 0, &err);
  if (res < 0)
    {
      report_error ("execute", res, &err);
      cci_close_req_handle (req);
      return;
    }

  for (row = 0; row < n_rows; row++)
    {
      char what[64];
      char *str = NULL;
      T_CCI_BIT bit;
      int ind = 0;

      res = cci_cursor (req, 1, row == 0 ? CCI_CURSOR_FIRST : CCI_CURSOR_CURRENT, &err);
      if (res >= 0)
	{
	  res = cci_fetch (req, &err);
	}
      if (res < 0)
	{
	  report_error ("fetch", res, &err);
	  break;
	}

      res = cci_get_data (req, 1, CCI_A_TYPE_STR, &str, &ind);
      if (res < 0)
	{
	  report_error ("cci_get_data STR", res, NULL);
	  continue;
	}
      sprintf (what, "row %d as CCI_A_TYPE_STR", row + 1);
      check_value (what, ind, str, strs[row]);

      memset (&bit, 0, sizeof (bit));
      ind = 0;
      res = cci_get_data (req, 1, CCI_A_TYPE_BIT, &bit, &ind);
      if (res < 0)
	{
	  report_error ("cci_get_data BIT", res, NULL);
	  continue;
	}
      check_no++;
      sprintf (what, "row %d as CCI_A_TYPE_BIT", row + 1);
      if (strs[row] == NULL ? ind == -1 : (ind >= 0 && bit.size == sizes[row]))
	{
	  printf ("  %d) %-34s OK   ind=%d size=%d\n", check_no, what, ind, ind < 0 ? -1 : bit.size);
	}
      else
	{
	  failed_checks++;
	  printf ("  %d) %-34s FAIL ind=%d size=%d, expected %s size=%d\n", check_no, what, ind,
		  ind < 0 ? -1 : bit.size, strs[row] == NULL ? "NULL" : "a value of", sizes[row]);
	}
    }

  cci_close_req_handle (req);
}

/* The first element of the collection in the first row has to be an empty value, not NULL. */
static void
check_set_element (int con, const char *sql)
{
  T_CCI_ERROR err;
  T_CCI_SET set = NULL;
  char *str = NULL;
  int req, res, ind = 0;

  memset (&err, 0, sizeof (err));
  printf ("\n  %s\n", sql);

  req = cci_prepare (con, (char *) sql, 0, &err);
  if (req < 0)
    {
      report_error ("prepare", req, &err);
      return;
    }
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
      res = cci_get_data (req, 1, CCI_A_TYPE_SET, &set, &ind);
    }
  if (res < 0 || ind < 0 || set == NULL)
    {
      report_error ("read the collection", res, &err);
      cci_close_req_handle (req);
      return;
    }

  ind = 0;
  res = cci_set_get (set, 1, CCI_A_TYPE_STR, &str, &ind);
  if (res < 0)
    {
      report_error ("cci_set_get", res, NULL);
    }
  else
    {
      check_value ("element 1 as CCI_A_TYPE_STR", ind, str, "");
    }

  cci_set_free (set);
  cci_close_req_handle (req);
}

/* cci_set_get() has to tell a NULL and B'' apart in a set that has not been sent to a server too. */
static void
check_made_set (void)
{
  static const char *const strs[] = { "", NULL, "A0" };
  unsigned char a0 = 0xa0;
  T_CCI_BIT bits[3];
  int inds[3] = { 0, 1, 0 };
  T_CCI_SET set = NULL;
  int i, res;

  printf ("\n  cci_set_make (VARBIT): B'', NULL, B'1010'\n");
  memset (bits, 0, sizeof (bits));
  bits[0].size = 0;
  bits[0].buf = (char *) "";
  bits[2].size = 1;
  bits[2].buf = (char *) &a0;

  res = cci_set_make (&set, CCI_U_TYPE_VARBIT, 3, bits, inds);
  if (res < 0)
    {
      report_error ("cci_set_make", res, NULL);
      return;
    }

  for (i = 0; i < 3; i++)
    {
      char what[64];
      char *str = NULL;
      int ind = 0;

      res = cci_set_get (set, i + 1, CCI_A_TYPE_STR, &str, &ind);
      if (res < 0)
	{
	  report_error ("cci_set_get", res, NULL);
	  continue;
	}
      sprintf (what, "made element %d as CCI_A_TYPE_STR", i + 1);
      check_value (what, ind, str, strs[i]);
    }

  cci_set_free (set);
}

static void
insert_bound (int con, const char *column, int id, T_CCI_A_TYPE a_type, void *value, T_CCI_U_TYPE u_type)
{
  char sql[MAX_LINE_LEN];
  T_CCI_ERROR err;
  int req, res;

  memset (&err, 0, sizeof (err));
  sprintf (sql, "INSERT INTO " TEST_TABLE " (id, %s) VALUES (?, ?)", column);
  req = cci_prepare (con, sql, 0, &err);
  if (req < 0)
    {
      report_error (sql, req, &err);
      return;
    }
  cci_bind_param (req, 1, CCI_A_TYPE_INT, &id, CCI_U_TYPE_INT, 0);
  res = cci_bind_param (req, 2, a_type, value, u_type, CCI_BIND_PTR);
  if (res >= 0)
    {
      res = cci_execute (req, 0, 0, &err);
    }
  if (res < 0)
    {
      report_error (sql, res, &err);
    }
  cci_close_req_handle (req);
}

/*
 * What a bind stores: NULL, B'', B'' whose buf is NULL and B'1010', then a set of B'', NULL and B'1010'.
 * A server before 11.5 stores B'' as NULL.
 */
static void
check_bind (int con)
{
  static const int sizes[] = { 0, 0, 0, 1 };
  static const int element_sizes[] = { 0, 0, 1 };
  const char *strs[] = { NULL, "", "", "A0" };
  const char *element_strs[] = { "", NULL, "A0" };
  unsigned char a0 = 0xa0;
  T_CCI_BIT bits[4];
  int inds[3] = { 0, 1, 0 };
  T_CCI_SET set = NULL;
  char version[MAX_VALUE_LEN] = "";
  int major = 0, minor = 0;
  int i, res;

  cci_get_db_version (con, version, sizeof (version));
  sscanf (version, "%d.%d", &major, &minor);
  if (major < 11 || (major == 11 && minor < 5))
    {
      strs[1] = NULL;
      strs[2] = NULL;
      element_strs[0] = NULL;
    }

  memset (bits, 0, sizeof (bits));
  bits[1].buf = (char *) "";
  bits[3].size = 1;
  bits[3].buf = (char *) &a0;

  for (i = 0; i < 4; i++)
    {
      insert_bound (con, "vb", 11 + i, CCI_A_TYPE_BIT, i == 0 ? NULL : &bits[i], CCI_U_TYPE_VARBIT);
    }
  check_query (con, "SELECT vb FROM " TEST_TABLE " WHERE id > 10 ORDER BY id", 4, strs, sizes);

  res = cci_set_make (&set, CCI_U_TYPE_VARBIT, 3, bits + 1, inds);
  if (res < 0)
    {
      report_error ("cci_set_make", res, NULL);
      return;
    }
  insert_bound (con, "vbs", 21, CCI_A_TYPE_SET, set, CCI_U_TYPE_SEQUENCE);
  cci_set_free (set);
  check_query (con, "SELECT x.e FROM " TEST_TABLE ", TABLE(vbs) AS x(e) WHERE id = 21", 3, element_strs, element_sizes);
}

int
main (int argc, char *argv[])
{
  static const char *const table_strs[] = { "", NULL, "A0" };
  static const int table_sizes[] = { 0, 0, 1 };
  static const char *const cast_strs[] = { "" };
  static const int cast_sizes[] = { 0 };
  const char *config_path = "cci_test.conf";
  T_CCI_ERROR err;
  int con, res;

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
  printf (" An empty BIT VARYING is a value, not NULL\n");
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
  res = exec_sql (con, "CREATE TABLE " TEST_TABLE " (id INT PRIMARY KEY, vb BIT VARYING(16),"
		  " vbs SEQUENCE OF BIT VARYING(16))", &err);
  if (res < 0)
    {
      report_error ("create table", res, &err);
      goto end;
    }
  res = exec_sql (con, "INSERT INTO " TEST_TABLE " (id, vb) VALUES (1, B''), (2, NULL), (3, B'1010')", &err);
  if (res < 0)
    {
      report_error ("insert", res, &err);
      goto drop;
    }

  check_query (con, "SELECT vb FROM " TEST_TABLE " ORDER BY id", 3, table_strs, table_sizes);
  check_query (con, "SELECT CAST('' AS BIT VARYING(80)) FROM db_root", 1, cast_strs, cast_sizes);
  check_set_element (con, "SELECT SEQUENCE{vb} FROM " TEST_TABLE " WHERE id = 1");
  check_made_set ();
  check_bind (con);

drop:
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
