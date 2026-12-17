/* test-filesys-capture.c
 *
 * Checks how the CameraFilesystem handles files added by a capture:
 *  - gp_filesystem_append() to a folder whose parent folders have not
 *    been listed yet, as on PTP cameras that do not report their storage
 *    at the root, keeps the folder it appends to,
 *  - gp_filesystem_append() lists the folder first, so index based
 *    drivers get the camera's numbering.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301  USA
 */
#include "config.h"

#include <stdio.h>
#include <string.h>

#include <gphoto2/gphoto2-file.h>
#include <gphoto2/gphoto2-filesys.h>
#include <gphoto2/gphoto2-result.h>

#ifdef __GNUC__
#define __unused__ __attribute__((unused))
#else
#define __unused__
#endif

#define DIR "/store/DCIM/100"

static int failures = 0;

#define CHECK(r) do { int ret_ = (r); if (ret_ < 0) { \
	printf ("FAIL %s:%d: %s returned %s\n", __FILE__, __LINE__, #r, gp_result_as_string (ret_)); \
	return 1; } } while (0)
#define EXPECT(cond) do { if (!(cond)) { \
	printf ("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

/* The fake camera: DIR holds 'files'. "/" and "/store" list no files,
 * like PTP storage roots. */
static const char *files[8];
static int nfiles;
static int file_list_calls;
/* like konica: the driver appends the files to the filesystem while
 * listing, instead of returning them in the list */
static int list_appends;
/* the listing fails, e.g. the camera was disconnected */
static int list_fails;

static int
file_list_func (CameraFilesystem *fs, const char *folder,
		CameraList *list, void __unused__ *data,
		GPContext *context)
{
	int i;

	file_list_calls++;
	if (list_fails)
		return GP_ERROR_IO;
	if (!strcmp (folder, DIR))
		for (i = 0; i < nfiles; i++) {
			if (list_appends)
				gp_filesystem_append (fs, folder, files[i], context);
			else
				gp_list_append (list, files[i], NULL);
		}
	return GP_OK;
}

static int
folder_list_func (CameraFilesystem __unused__ *fs, const char *folder,
		  CameraList *list, void __unused__ *data,
		  GPContext __unused__ *context)
{
	/* Like the OM-D bodies: the storage is not reported at the root. */
	if (!strcmp (folder, "/store"))
		gp_list_append (list, "DCIM", NULL);
	if (!strcmp (folder, "/store/DCIM"))
		gp_list_append (list, "100", NULL);
	return GP_OK;
}

static int
get_info_func (CameraFilesystem __unused__ *fs, const char __unused__ *folder,
	       const char __unused__ *file, CameraFileInfo *info,
	       void __unused__ *data, GPContext __unused__ *context)
{
	info->preview.fields = GP_FILE_INFO_NONE;
	info->file.fields = GP_FILE_INFO_NONE;
	return GP_OK;
}

/* The fake camera has no file data: anything read must come from what
 * the filesystem itself holds. */
static int
get_file_func (CameraFilesystem __unused__ *fs, const char __unused__ *folder,
	       const char __unused__ *filename, CameraFileType __unused__ type,
	       CameraFile __unused__ *file, void __unused__ *data,
	       GPContext __unused__ *context)
{
	return GP_ERROR_FILE_NOT_FOUND;
}

static int
del_file_func (CameraFilesystem __unused__ *fs, const char *folder,
	       const char *filename, void __unused__ *data,
	       GPContext __unused__ *context)
{
	int i;

	if (strcmp (folder, DIR))
		return GP_ERROR_FILE_NOT_FOUND;
	for (i = 0; i < nfiles; i++) {
		if (!strcmp (files[i], filename)) {
			for (; i < nfiles - 1; i++)
				files[i] = files[i + 1];
			nfiles--;
			return GP_OK;
		}
	}
	return GP_ERROR_FILE_NOT_FOUND;
}

static CameraFilesystemFuncs fsfuncs = {
	.file_list_func = file_list_func,
	.folder_list_func = folder_list_func,
	.get_info_func = get_info_func,
	.get_file_func = get_file_func,
	.del_file_func = del_file_func,
};

static void
camera_has (int n, const char **names)
{
	int i;

	for (i = 0; i < n; i++)
		files[i] = names[i];
	nfiles = n;
}

static int
new_fs (CameraFilesystem **fs)
{
	CHECK (gp_filesystem_new (fs));
	CHECK (gp_filesystem_set_funcs (*fs, &fsfuncs, NULL));
	file_list_calls = 0;
	list_appends = 0;
	list_fails = 0;
	return 0;
}

/* gp_filesystem_append() to a folder whose parents have not been listed
 * yet: it creates them, lists the folder, which lists the parents, and
 * appends to the folder it created. Listing the parents must not free that
 * folder (run with AddressSanitizer to see it on a regression). It lists
 * the folder first, so index based drivers number the new file as the
 * camera does. */
static int
test_append_index (GPContext *context)
{
	static const char *names[] = { "a.jpg", "b.jpg", "c.jpg", "new.jpg" };
	CameraFilesystem *fs;

	printf ("* gp_filesystem_append numbering\n");
	camera_has (4, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append (fs, DIR, "new.jpg", context));
	EXPECT (file_list_calls == 1);
	EXPECT (gp_filesystem_number (fs, DIR, "new.jpg", context) == 3);
	EXPECT (gp_filesystem_count (fs, DIR, context) == 4);

	CHECK (gp_filesystem_free (fs));
	return 0;
}

int
main (void)
{
	GPContext *context = gp_context_new ();

	/* Run every scenario; one that stops early counts as a failure. */
	failures += test_append_index (context);

	gp_context_unref (context);
	printf ("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
	return failures ? 1 : 0;
}
