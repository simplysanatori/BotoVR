/* Copyright 2026 Boto VR
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * mupen64plus-core's osal/files.h for Windows. Its paths are UTF-8. Boto VR gives the core every folder
 * it may write to, so there are no folders of the user's own to find. */

#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "osal/files.h"

static wchar_t* wide(const char* text)
{
  const int length = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
  wchar_t* out = length > 0 ? (wchar_t*)malloc(length * sizeof(*out)) : NULL;
  if (out != NULL)
    MultiByteToWideChar(CP_UTF8, 0, text, -1, out, length);
  return out;
}

static int is_folder(const char* path)
{
  wchar_t* w = wide(path);
  const DWORD attributes = w != NULL ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
  free(w);
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static void make_folder(const char* path)
{
  wchar_t* w = wide(path);
  if (w != NULL)
    CreateDirectoryW(w, NULL);
  free(w);
}

int osal_mkdirp(const char* dirpath, int mode)
{
  char* path = _strdup(dirpath);
  char* at;
  (void)mode;
  if (path == NULL)
    return 1;
  /* Every parent in turn. A drive or a share can't be made, which is fine: the last check tells. */
  for (at = path + 1; (at = strpbrk(at, OSAL_DIR_SEPARATORS)) != NULL; at++)
  {
    const char separator = *at;
    *at = '\0';
    make_folder(path);
    *at = separator;
  }
  make_folder(path);
  free(path);
  return is_folder(dirpath) ? 0 : 1;
}

const char* osal_get_shared_filepath(const char* filename, const char* firstsearch, const char* secondsearch)
{
  static char path[PATH_MAX];
  const char* const folders[2] = {firstsearch, secondsearch};
  int i;
  for (i = 0; i < 2; i++)
  {
    wchar_t* w;
    DWORD attributes;
    if (folders[i] == NULL)
      continue;
    snprintf(path, sizeof(path), "%s\\%s", folders[i], filename);
    w = wide(path);
    attributes = w != NULL ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    free(w);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
      return path;
  }
  return NULL;
}

const char* osal_get_user_configpath(void) { return NULL; }
const char* osal_get_user_datapath(void) { return NULL; }
const char* osal_get_user_cachepath(void) { return NULL; }

FILE* osal_file_open(const char* filename, const char* mode)
{
  wchar_t* w_name = wide(filename);
  wchar_t* w_mode = wide(mode);
  FILE* file = w_name != NULL && w_mode != NULL ? _wfopen(w_name, w_mode) : NULL;
  free(w_name);
  free(w_mode);
  return file;
}

gzFile osal_gzopen(const char* filename, const char* mode)
{
  wchar_t* w = wide(filename);
  gzFile file = w != NULL ? gzopen_w(w, mode) : NULL;
  free(w);
  return file;
}
