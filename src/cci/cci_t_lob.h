/*
 * Copyright (C) 2008 Search Solution Corporation. 
 * Copyright (c) 2016 CUBRID Corporation.
 *
 * Redistribution and use in source and binary forms, with or without modification,
 * are permitted provided that the following conditions are met:
 *
 * - Redistributions of source code must retain the above copyright notice,
 *   this list of conditions and the following disclaimer.
 *
 * - Redistributions in binary form must reproduce the above copyright notice,
 *   this list of conditions and the following disclaimer in the documentation
 *   and/or other materials provided with the distribution.
 *
 * - Neither the name of the <ORGANIZATION> nor the names of its contributors
 *   may be used to endorse or promote products derived from this software without
 *   specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT,
 * INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA,
 * OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY
 * OF SUCH DAMAGE.
 *
 */


/*
 * cci_t_lob.h -
 */

#ifndef	_CCI_T_LOB_H_
#define	_CCI_T_LOB_H_

#ident "$Id$"

/************************************************************************
 * IMPORTED SYSTEM HEADER FILES						*
 ************************************************************************/

/************************************************************************
 * IMPORTED OTHER HEADER FILES						*
 ************************************************************************/

#include "cci_common.h"
#include "cas_cci.h"

/************************************************************************
 * EXPORTED DEFINITIONS							*
 ************************************************************************/

#define LOB_IO_LENGTH 131072

/************************************************************************
 * EXPORTED TYPE DEFINITIONS						*
 ************************************************************************/

typedef struct
{
  T_CCI_U_TYPE type;
  int handle_size;
  char *handle;
} T_LOB;

/* An internal LOB of at most this many bytes is read whole and bound by its content, with no stream: the server's
 * INTERNAL_LOB_NO_STREAM_MAX.  The other two are what one CAS_FC_INTERNAL_LOB_READ takes. */
#define INTERNAL_LOB_NO_STREAM_MAX (64 * 1024)
#define INTERNAL_LOB_READ_MAX_COUNT 1024
#define INTERNAL_LOB_READ_MAX_BYTES (1024 * 1024)
/* the content one statement binds; a value past it is uploaded, so many small ones do not make one huge request */
#define INTERNAL_LOB_BIND_MAX_BYTES (16 * 1024 * 1024)

typedef struct
{
  char *locator;		/* NULL when the row's value is not a small one stored */
  int locator_len;
  int length;			/* bytes */
  bool asked;			/* a request asked for it */
  int handles;			/* handles made of it that have not read it */
  char *content;		/* given by the server and not taken by its handles yet */
} T_INTERNAL_LOB_BATCH_VALUE;

/* The small values of one column of one fetch, one per row. When a handle reads its value, the next ones of the
 * column are asked for in the same request: as many as the application has been reading one after another, starting
 * from the value alone. The statement and the handles made from the values share it; the values go with the fetch. */
typedef struct t_internal_lob_batch T_INTERNAL_LOB_BATCH;
struct t_internal_lob_batch
{
  T_MUTEX mutex;
  volatile int ref_count;
  int count;			/* rows; 0 once the fetch is gone */
  int next;			/* the row of the value after those the last request asked for */
  int window;			/* values the last request asked for */
  T_INTERNAL_LOB_BATCH_VALUE *values;
};

/* the value an internal LOB handle (T_INTERNAL_LOB_HANDLE) holds */
typedef enum
{
  INTERNAL_LOB_HELD,		/* made by cci_blob_new: the content, uploaded when bound */
  INTERNAL_LOB_REF,		/* fetched: the locator, read from the server */
  INTERNAL_LOB_INLINE		/* fetched: the content itself (a value with no storage) */
} T_INTERNAL_LOB_STATE;

/* What cci_blob_new on PROTOCOL_V13 and a fetch of an internal BLOB/CLOB give the application. The first member is
 * where T_LOB has its LOB type; this one has a type no T_LOB has, so one T_CCI_BLOB can point at either. */
typedef struct
{
  T_CCI_U_TYPE upload_type;	/* CCI_U_TYPE_INTERNAL_BLOB/CLOB_UPLOAD: what the value goes up as when bound */
  T_INTERNAL_LOB_STATE state;
  INT64 length;			/* bytes */
  INT64 id;			/* unique in the process: owner mark of a connection's read slot */
  char *bytes;			/* HELD: the content up to INTERNAL_LOB_MEM_MAX; INLINE: the content; REF: the locator */
  int bytes_size;		/* HELD: allocated; INLINE, REF: used */
  int spill_fd;			/* HELD past INTERNAL_LOB_MEM_MAX: the whole content in an unlinked temp file; else -1 */
  int read_con_id;		/* REF: the connection that read it last, 0 if none */
  T_INTERNAL_LOB_BATCH *batch;	/* REF, small: what reads it, NULL once it did */
  int batch_index;		/* its row in batch */
  char *content;		/* REF, small: the whole content once read */
} T_INTERNAL_LOB_HANDLE;

#define INTERNAL_LOB_MEM_MAX (1024 * 1024)
#define INTERNAL_LOB_MAX_LENGTH ((INT64) 1 << 32)

#define IS_INTERNAL_LOB_HANDLE(p) \
  (((T_LOB *) (p))->type == CCI_U_TYPE_INTERNAL_BLOB_UPLOAD || ((T_LOB *) (p))->type == CCI_U_TYPE_INTERNAL_CLOB_UPLOAD)
/* CCI_U_TYPE_BLOB/CLOB */
#define INTERNAL_LOB_TYPE(lob) \
  (((lob)->upload_type == CCI_U_TYPE_INTERNAL_BLOB_UPLOAD) ? CCI_U_TYPE_BLOB : CCI_U_TYPE_CLOB)

/************************************************************************
 * EXPORTED FUNCTION PROTOTYPES						*
 ************************************************************************/
extern INT64 t_lob_get_size (char *pack_bytes);
extern void t_lob_set_size (T_LOB * lob, INT64 new_size);

extern int t_internal_lob_new (T_CCI_U_TYPE type, T_INTERNAL_LOB_HANDLE ** lob);
extern int t_internal_lob_from_fetch (T_CCI_U_TYPE type, T_CCI_INTERNAL_LOB * fetched, T_INTERNAL_LOB_HANDLE ** lob);
extern int t_internal_lob_write (T_INTERNAL_LOB_HANDLE * lob, INT64 pos, int length, const char *buf);
extern int t_internal_lob_read (T_INTERNAL_LOB_HANDLE * lob, INT64 pos, int length, char *buf);
extern void t_internal_lob_free (T_INTERNAL_LOB_HANDLE * lob);
extern T_INTERNAL_LOB_BATCH *t_internal_lob_batch_new (int count);
extern bool t_internal_lob_batch_set (T_INTERNAL_LOB_BATCH * batch, int row, T_CCI_INTERNAL_LOB * lob);
extern void t_internal_lob_batch_close (T_INTERNAL_LOB_BATCH * batch);
extern void t_internal_lob_batch_release (T_INTERNAL_LOB_BATCH * batch);

/************************************************************************
 * EXPORTED VARIABLES							*
 ************************************************************************/

#endif /* _CCI_T_LOB_H_ */
