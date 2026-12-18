/* test-filesys-capture.c
 *
 * Checks how the CameraFilesystem handles files added by a capture:
 *  - gp_filesystem_append_captured() adds a file to a folder that has not
 *    been listed yet without listing it, and the file can be looked up
 *    without a listing,
 *  - index lookups (gp_filesystem_number/name/count) still match the
 *    camera's order, also after the captured file has been deleted,
 *  - a full listing returns the camera's files in its order, keeps what
 *    is known about the captured file and keeps a captured file that the
 *    camera does not list (e.g. a folder the driver lists as empty),
 *  - gp_filesystem_append() still lists the folder first, so index based
 *    drivers get the camera's numbering,
 *  - a virtual file kept only in memory (an image captured to the
 *    camera's RAM) survives a later listing of its folder,
 *  - creating the parent folders and listing them again keeps the file.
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

static int
put_file_func (CameraFilesystem __unused__ *fs, const char __unused__ *folder,
	       const char __unused__ *filename, CameraFileType __unused__ type,
	       CameraFile __unused__ *file, void __unused__ *data,
	       GPContext __unused__ *context)
{
	return GP_OK;
}

static CameraFilesystemFuncs fsfuncs = {
	.file_list_func = file_list_func,
	.folder_list_func = folder_list_func,
	.get_info_func = get_info_func,
	.get_file_func = get_file_func,
	.del_file_func = del_file_func,
	.put_file_func = put_file_func,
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

/* A driver that appends the files while listing must still get a
 * working listing that includes the captured file once, in its order. */
static int
test_captured_driver_appends (GPContext *context)
{
	static const char *names[] = { "a.jpg", "b.jpg", "new.jpg" };
	CameraFilesystem *fs;
	CameraList *list;
	const char *name;
	int i;

	printf ("* listing by a driver that appends while listing\n");
	CHECK (gp_list_new (&list));
	camera_has (3, names);
	if (new_fs (&fs))
		return 1;
	list_appends = 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	CHECK (gp_filesystem_list_files (fs, DIR, list, context));
	EXPECT (gp_list_count (list) == 3);
	for (i = 0; i < 3 && i < gp_list_count (list); i++) {
		CHECK (gp_list_get_name (list, i, &name));
		EXPECT (!strcmp (name, names[i]));
	}

	CHECK (gp_filesystem_free (fs));
	CHECK (gp_list_free (list));
	return 0;
}

/* A failed first listing must keep the captured file and what is known
 * about it; the next listing queries the camera again. */
static int
test_captured_listing_fails (GPContext *context)
{
	static const char *names[] = { "a.jpg", "new.jpg" };
	CameraFilesystem *fs;
	CameraFileInfo info;
	CameraList *list;

	printf ("* failed listing after a capture\n");
	CHECK (gp_list_new (&list));
	camera_has (2, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	memset (&info, 0, sizeof (info));
	info.file.fields = GP_FILE_INFO_SIZE;
	info.file.size = 1234;
	CHECK (gp_filesystem_set_info_noop (fs, DIR, "new.jpg", info, context));

	list_fails = 1;
	EXPECT (gp_filesystem_list_files (fs, DIR, list, context) < GP_OK);
	EXPECT (file_list_calls == 1);

	/* still known without asking the camera */
	memset (&info, 0, sizeof (info));
	CHECK (gp_filesystem_get_info (fs, DIR, "new.jpg", &info, context));
	EXPECT (file_list_calls == 1);
	EXPECT ((info.file.fields & GP_FILE_INFO_SIZE) && info.file.size == 1234);

	/* the next listing queries the camera again and keeps the info */
	list_fails = 0;
	CHECK (gp_filesystem_list_files (fs, DIR, list, context));
	EXPECT (file_list_calls == 2);
	EXPECT (gp_list_count (list) == 2);
	EXPECT (gp_filesystem_number (fs, DIR, "new.jpg", context) == 1);
	memset (&info, 0, sizeof (info));
	CHECK (gp_filesystem_get_info (fs, DIR, "new.jpg", &info, context));
	EXPECT ((info.file.fields & GP_FILE_INFO_SIZE) && info.file.size == 1234);

	CHECK (gp_filesystem_free (fs));
	CHECK (gp_list_free (list));
	return 0;
}

/* A captured file can be looked up without listing the folder; looking
 * up another file still lists it. */
static int
test_captured_lookup (GPContext *context)
{
	static const char *names[] = { "a.jpg", "b.jpg", "c.jpg", "new.jpg" };
	CameraFilesystem *fs;
	CameraFileInfo info;

	printf ("* captured file looked up without a listing\n");
	camera_has (4, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	CHECK (gp_filesystem_get_info (fs, DIR, "new.jpg", &info, context));
	EXPECT (file_list_calls == 0);

	CHECK (gp_filesystem_get_info (fs, DIR, "a.jpg", &info, context));
	EXPECT (file_list_calls == 1);

	CHECK (gp_filesystem_free (fs));
	return 0;
}

/* Index lookups list the folder first, so they match the camera. */
static int
test_captured_index (GPContext *context)
{
	static const char *names[] = { "a.jpg", "b.jpg", "c.jpg", "new.jpg" };
	CameraFilesystem *fs;
	const char *name;

	printf ("* index lookups after a captured file\n");
	camera_has (4, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	EXPECT (gp_filesystem_number (fs, DIR, "new.jpg", context) == 3);
	EXPECT (gp_filesystem_count (fs, DIR, context) == 4);
	CHECK (gp_filesystem_name (fs, DIR, 0, &name, context));
	EXPECT (!strcmp (name, "a.jpg"));
	CHECK (gp_filesystem_name (fs, DIR, 3, &name, context));
	EXPECT (!strcmp (name, "new.jpg"));

	CHECK (gp_filesystem_free (fs));
	return 0;
}

/* Deleting the captured file before any listing must not leave a folder
 * that index lookups report as empty. */
static int
test_captured_deleted (GPContext *context)
{
	static const char *names[] = { "a.jpg", "b.jpg", "c.jpg", "new.jpg" };
	CameraFilesystem *fs;
	const char *name;

	printf ("* captured file deleted before the first listing\n");
	camera_has (4, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	CHECK (gp_filesystem_delete_file (fs, DIR, "new.jpg", context));
	EXPECT (nfiles == 3);
	EXPECT (gp_filesystem_count (fs, DIR, context) == 3);
	CHECK (gp_filesystem_name (fs, DIR, 2, &name, context));
	EXPECT (!strcmp (name, "c.jpg"));

	CHECK (gp_filesystem_free (fs));
	return 0;
}

/* A full listing returns the camera's files in its order and keeps what
 * is known about the captured file. A captured file the camera does not
 * list is kept at the end, as gp_filesystem_append() would have. */
static int
test_captured_listing (GPContext *context)
{
	static const char *names[] = { "a.jpg", "b.jpg", "new.jpg" };
	static const char *expect[] = { "a.jpg", "b.jpg", "new.jpg", "unlisted.jpg" };
	CameraFilesystem *fs;
	CameraFileInfo info;
	CameraList *list;
	const char *name;
	int i;

	printf ("* full listing after a capture\n");
	CHECK (gp_list_new (&list));
	camera_has (3, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	memset (&info, 0, sizeof (info));
	info.file.fields = GP_FILE_INFO_SIZE;
	info.file.size = 1234;
	CHECK (gp_filesystem_set_info_noop (fs, DIR, "new.jpg", info, context));
	CHECK (gp_filesystem_append_captured (fs, DIR, "unlisted.jpg", context));

	CHECK (gp_filesystem_list_files (fs, DIR, list, context));
	EXPECT (gp_list_count (list) == 4);
	for (i = 0; i < 4 && i < gp_list_count (list); i++) {
		CHECK (gp_list_get_name (list, i, &name));
		EXPECT (!strcmp (name, expect[i]));
	}

	memset (&info, 0, sizeof (info));
	CHECK (gp_filesystem_get_info (fs, DIR, "new.jpg", &info, context));
	EXPECT ((info.file.fields & GP_FILE_INFO_SIZE) && info.file.size == 1234);

	CHECK (gp_filesystem_free (fs));
	CHECK (gp_list_free (list));
	return 0;
}

/* A driver that lists a folder it cannot resolve as empty (ptp2's
 * generic_list_func() does) must not make the captured file disappear. */
static int
test_captured_empty_listing (GPContext *context)
{
	CameraFilesystem *fs;
	CameraFileInfo info;
	CameraList *list;
	const char *name;

	printf ("* folder listed as empty after a capture\n");
	CHECK (gp_list_new (&list));
	camera_has (0, NULL);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	CHECK (gp_filesystem_list_files (fs, DIR, list, context));
	EXPECT (gp_list_count (list) == 1);
	if (gp_list_count (list) == 1) {
		CHECK (gp_list_get_name (list, 0, &name));
		EXPECT (!strcmp (name, "new.jpg"));
	}
	CHECK (gp_filesystem_get_info (fs, DIR, "new.jpg", &info, context));
	EXPECT (gp_filesystem_number (fs, DIR, "new.jpg", context) == 0);

	CHECK (gp_filesystem_free (fs));
	CHECK (gp_list_free (list));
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

/* An image captured to the camera's RAM lives only in the filesystem:
 * listing its folder must not drop it or its data. */
static int
test_virtual_file (GPContext *context)
{
	static const char data[] = "image data";
	CameraFilesystem *fs;
	CameraFile *file, *got;
	CameraList *list;
	const char *name, *got_data;
	unsigned long got_size;

	printf ("* virtual file survives a listing\n");
	CHECK (gp_list_new (&list));
	camera_has (0, NULL);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_file_new (&file));
	CHECK (gp_file_append (file, data, sizeof (data)));
	CHECK (gp_filesystem_append (fs, "/", "capt0000.jpg", context));
	CHECK (gp_filesystem_set_file_noop (fs, "/", "capt0000.jpg", GP_FILE_TYPE_NORMAL, file, context));
	gp_file_unref (file);

	CHECK (gp_filesystem_list_files (fs, "/", list, context));
	EXPECT (gp_list_count (list) == 1);
	if (gp_list_count (list) == 1) {
		CHECK (gp_list_get_name (list, 0, &name));
		EXPECT (!strcmp (name, "capt0000.jpg"));
	}

	CHECK (gp_file_new (&got));
	CHECK (gp_filesystem_get_file (fs, "/", "capt0000.jpg", GP_FILE_TYPE_NORMAL, got, context));
	CHECK (gp_file_get_data_and_size (got, &got_data, &got_size));
	EXPECT (got_size == sizeof (data) && !memcmp (got_data, data, sizeof (data)));
	gp_file_unref (got);

	CHECK (gp_filesystem_free (fs));
	CHECK (gp_list_free (list));
	return 0;
}

/* Adding the captured file creates /store, /store/DCIM and DIR; listing
 * the parents afterwards must keep the folder and the file. */
static int
test_parent_listing (GPContext *context)
{
	static const char *names[] = { "a.jpg", "new.jpg" };
	CameraFilesystem *fs;
	CameraList *list;
	CameraFileInfo info;

	printf ("* parent folders listed after the capture\n");
	CHECK (gp_list_new (&list));
	camera_has (2, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	CHECK (gp_filesystem_list_folders (fs, "/store", list, context));
	EXPECT (gp_list_count (list) == 1);
	CHECK (gp_filesystem_list_folders (fs, "/store/DCIM", list, context));
	EXPECT (gp_list_count (list) == 1);

	CHECK (gp_filesystem_get_info (fs, DIR, "new.jpg", &info, context));
	EXPECT (file_list_calls == 0);
	EXPECT (gp_filesystem_number (fs, DIR, "new.jpg", context) == 1);

	CHECK (gp_filesystem_free (fs));
	CHECK (gp_list_free (list));
	return 0;
}

/* The captured file is deleted before any listing, then the first listing
 * fails: index lookups afterwards must still list the folder instead of
 * reporting it as empty. */
static int
test_captured_deleted_listing_fails (GPContext *context)
{
	static const char *names[] = { "a.jpg", "b.jpg", "new.jpg" };
	CameraFilesystem *fs;
	CameraList *list;

	printf ("* failed listing after the captured file was deleted\n");
	CHECK (gp_list_new (&list));
	camera_has (3, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	CHECK (gp_filesystem_delete_file (fs, DIR, "new.jpg", context));
	list_fails = 1;
	EXPECT (gp_filesystem_list_files (fs, DIR, list, context) < GP_OK);
	list_fails = 0;

	EXPECT (gp_filesystem_count (fs, DIR, context) == 2);

	CHECK (gp_filesystem_free (fs));
	CHECK (gp_list_free (list));
	return 0;
}

/* Resetting the filesystem forgets captured files: an unlisted folder
 * that is empty again is left alone, as before. */
static int
test_captured_reset (GPContext *context)
{
	static const char *names[] = { "a.jpg", "b.jpg" };
	CameraFilesystem *fs;

	printf ("* reset after a capture\n");
	camera_has (2, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, "/", "capt.jpg", context));
	CHECK (gp_filesystem_reset (fs));
	file_list_calls = 0;
	EXPECT (gp_filesystem_count (fs, "/", context) == 0);
	EXPECT (file_list_calls == 0);

	CHECK (gp_filesystem_free (fs));
	return 0;
}

/* An unlisted folder's entry of the same name is stale (here a file
 * uploaded before the camera reused its name for a capture): the captured
 * file replaces it, is found without a listing and is not served from the
 * stale entry's cached data. */
static int
test_captured_replaces_stale (GPContext *context)
{
	static const char *names[] = { "a.jpg", "new.jpg" };
	static const char data[] = "stale data";
	CameraFilesystem *fs;
	CameraFile *file;
	CameraFileInfo info;

	printf ("* captured file replaces a stale entry of the same name\n");
	camera_has (2, names);
	if (new_fs (&fs))
		return 1;

	CHECK (gp_filesystem_append_captured (fs, DIR, "a.jpg", context));
	CHECK (gp_file_new (&file));
	CHECK (gp_file_append (file, data, sizeof (data)));
	CHECK (gp_filesystem_put_file (fs, DIR, "new.jpg", GP_FILE_TYPE_NORMAL, file, context));
	gp_file_unref (file);
	EXPECT (file_list_calls == 0);

	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	CHECK (gp_filesystem_get_info (fs, DIR, "new.jpg", &info, context));
	EXPECT (file_list_calls == 0);

	/* the fake camera has no data, so nothing may be served */
	CHECK (gp_file_new (&file));
	EXPECT (gp_filesystem_get_file (fs, DIR, "new.jpg", GP_FILE_TYPE_NORMAL, file, context) == GP_ERROR_FILE_NOT_FOUND);
	gp_file_unref (file);
	EXPECT (file_list_calls == 0);

	/* added twice is still not an error, and keeps the entry */
	CHECK (gp_filesystem_append_captured (fs, DIR, "new.jpg", context));
	CHECK (gp_filesystem_get_info (fs, DIR, "new.jpg", &info, context));
	EXPECT (file_list_calls == 0);

	CHECK (gp_filesystem_free (fs));
	return 0;
}

int
main (void)
{
	GPContext *context = gp_context_new ();

	/* Run every scenario; one that stops early counts as a failure. */
	failures += test_captured_lookup (context);
	failures += test_captured_index (context);
	failures += test_captured_deleted (context);
	failures += test_captured_listing (context);
	failures += test_captured_empty_listing (context);
	failures += test_append_index (context);
	failures += test_virtual_file (context);
	failures += test_parent_listing (context);
	failures += test_captured_driver_appends (context);
	failures += test_captured_listing_fails (context);
	failures += test_captured_deleted_listing_fails (context);
	failures += test_captured_reset (context);
	failures += test_captured_replaces_stale (context);

	gp_context_unref (context);
	printf ("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
	return failures ? 1 : 0;
}
