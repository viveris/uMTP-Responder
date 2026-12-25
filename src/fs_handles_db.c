/*
 * uMTP Responder
 * Copyright (c) 2018 - 2026 Viveris Technologies
 *
 * uMTP Responder is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3.0 of the License, or (at your option) any later version.
 *
 * uMTP Responder is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License version 3 for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with uMTP Responder; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

/**
 * @file   fs_handles_db.c
 * @brief  Local file system helpers and handles database management.
 * @author Jean-François DEL NERO <Jean-Francois.DELNERO@viveris.fr>
 */

#include "buildconf.h"

#include <inttypes.h>
#include <pthread.h>
#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>

#include "mtp.h"
#include "mtp_helpers.h"
#include "mtp_sanitize.h"

#include "fs_handles_db.h"
#include "inotify.h"
#include "logs_out.h"
#include "hash_utils.h"

int fs_remove_tree( char *folder )
{
	struct dirent *d;
	DIR * dir;
	struct stat64 fileStat;
	char * tmpstr;
	int del_fail;

	del_fail = 0;

	dir = opendir (folder);
	if( dir )
	{
		do
		{
			d = readdir (dir);
			if( d )
			{
				tmpstr = malloc (strlen(folder) + strlen(d->d_name) + 4 );
				if( tmpstr )
				{
					strcpy(tmpstr,folder);
					strcat(tmpstr,"/");
					strcat(tmpstr,d->d_name);

					memset(&fileStat,0,sizeof(struct stat64));
					if( !lstat64 (tmpstr, &fileStat) )
					{
						if ( S_ISDIR ( fileStat.st_mode ) )
						{
							if( strcmp(d->d_name,"..") && strcmp(d->d_name,".") )
							{
								if( fs_remove_tree(tmpstr) )
									del_fail = 1;
							}
						}
						else
						{
							if( remove(tmpstr) )
								del_fail = 1;
						}
					}

					free(tmpstr);
				}
				else
				{
					del_fail = 1;
				}
			}
		}while(d);

		closedir(dir);

		if( remove(folder) )
			del_fail = 1;
	}
	else
	{
		del_fail = 1;
	}

	return del_fail;
}

int fs_entry_stat(char *path, filefoundinfo* fileinfo)
{
	struct stat64 fileStat;
	int i;

	memset(&fileStat,0,sizeof(struct stat64));
	if( !stat64 (path, &fileStat) )
	{
		if ( S_ISDIR ( fileStat.st_mode ) )
			fileinfo->isdirectory = 1;
		else
			fileinfo->isdirectory = 0;

		fileinfo->size = fileStat.st_size;

		i = strlen(path);
		while( i )
		{
			if( path[i] == '/' )
			{
				i++;
				break;
			}
			i--;
		}

		strncpy(fileinfo->filename,&path[i],FS_HANDLE_MAX_FILENAME_SIZE);
		fileinfo->filename[FS_HANDLE_MAX_FILENAME_SIZE] = '\0';

		return 1;
	}

	PRINT_WARN("stat64(%s) error: %s",path, strerror(errno));
	fileinfo->size = 0;
	fileinfo->filename[0] = '\0';

	return 0;
}

DIR * fs_find_first_file(char *folder, filefoundinfo* fileinfo)
{
	struct dirent *d;
	DIR * dir;
	char * tmpstr;

	dir = opendir (folder);
	if( dir )
	{
		while ((d = readdir (dir)) != NULL)
		{
			tmpstr = malloc (strlen(folder) + strlen(d->d_name) + 4 );
			if( tmpstr )
			{
				strcpy(tmpstr,folder);
				strcat(tmpstr,"/");
				strcat(tmpstr,d->d_name);

				if( fs_entry_stat(tmpstr, fileinfo) )
				{
					free(tmpstr);
					return (void*)dir;
				}

				free(tmpstr);
			}
		}

		closedir(dir);
		dir = NULL;
	}

	return dir;
}

int fs_find_next_file(DIR* dir, char *folder, filefoundinfo* fileinfo)
{
	int ret;
	struct dirent *d;
	char * tmpstr;

	if(!dir)
		return 0;

	ret = 0;

	while ((d = readdir (dir)) != NULL)
	{
		tmpstr = malloc (strlen(folder) + strlen(d->d_name) + 4 );
		if( tmpstr )
		{
			strcpy(tmpstr,folder);
			strcat(tmpstr,"/");
			strcat(tmpstr,d->d_name);

			if( fs_entry_stat(tmpstr, fileinfo) )
			{
				// Valid entry
				ret = 1;
				free(tmpstr);
				return ret;
			}

			free(tmpstr);
		}
	}

	return ret;
}

int fs_find_close(DIR* dir)
{
	if( dir )
		closedir( dir );

	return 0;
}

fs_handles_db * init_fs_db(void * mtp_ctx)
{
	fs_handles_db * db;

	PRINT_DEBUG("init_fs_db called");

	db = (fs_handles_db *)malloc(sizeof(fs_handles_db));
	if( db )
	{
		memset(db,0,sizeof(fs_handles_db));
		db->next_handle = 0x00000001;
		db->mtp_ctx = mtp_ctx;
	}

	return db;
}

void deinit_fs_db(fs_handles_db * fsh)
{
	if (fsh)
	{
		for (int i = 0; i < HASH_TABLE_SIZE; i++)
		{
			hash_node *node = &fsh->hash_table_by_name[i];
			if (node->entries)
			{
				for (uint32_t j = 0; j < node->size; j++)
				{
					if (node->entries[j]->watch_descriptor != -1)
					{
						inotify_handler_rmwatch(fsh->mtp_ctx, node->entries[j]->watch_descriptor);
					}

				}
				free(node->entries);
			}

			// Same entries, indexed by handle.
			free(fsh->hash_table_by_handle[i].entries);
		}

		entry_close(fsh, fsh->entry_list);

		// Free pool memory
		fs_entry_pool_block *current = fsh->pool_head;
		while (current)
		{
			fs_entry_pool_block *next = current->next;
			for (int i = 0; i < POOL_BLOCK_SIZE; i++)
			{
				if (current->entries[i].name)
				{
					free(current->entries[i].name);
				}
			}
			free(current);
			current = next;
		}

		free(fsh);
	}
}

fs_entry * search_entry(fs_handles_db * db, filefoundinfo *fileinfo, uint32_t parent, uint32_t storage_id)
{
	if( !db )
		return NULL;

	return find_entry(db, fileinfo->filename, parent, storage_id);
}

fs_entry * alloc_entry(fs_handles_db * db, filefoundinfo *fileinfo, uint32_t parent, uint32_t storage_id)
{
	fs_entry * entry;

	if (db->pool_free_count == 0)
	{
		if (!allocate_pool_block(db))
		{
			return NULL;
		}
	}

	entry = &db->pool_head->entries[--db->pool_free_count];
	memset(entry, 0, sizeof(fs_entry));

	entry->handle = db->next_handle;
	db->next_handle++;
	entry->parent = parent;
	entry->storage_id = storage_id;

	entry->name = strdup(fileinfo->filename);
	if( !entry->name )
	{
		memset(entry, 0, sizeof(fs_entry));
		db->pool_free_count++;
		db->next_handle--;

		return NULL;
	}

	entry->size = fileinfo->size;

	entry->file_descriptor = -1;
	entry->watch_descriptor = -1;

	if (fileinfo->isdirectory)
		entry->flags = ENTRY_IS_DIR;
	else
		entry->flags = 0x00000000;

	// Add entry to hash table
	insert_entry(db, entry);

	// Maintain backward compatibility with list linkage
	entry->next = db->entry_list;
	db->entry_list = entry;

	return entry;
}

fs_entry * alloc_root_entry(fs_handles_db * db, uint32_t storage_id)
{
	fs_entry * entry;

	if (!db)
		return NULL;

	if (db->pool_free_count == 0)
	{
		if (!allocate_pool_block(db))
		{
			return NULL;
		}
	}

	entry = &db->pool_head->entries[--db->pool_free_count];
	memset(entry, 0, sizeof(fs_entry));

	entry->handle = 0x00000000;
	entry->parent = 0x00000000;
	entry->storage_id = storage_id;

	entry->name = strdup("/");
	if (!entry->name)
	{
		return NULL;
	}

	entry->size = 1;
	entry->file_descriptor = -1;
	entry->watch_descriptor = -1;
	entry->flags = ENTRY_IS_DIR;

	// Add root entry to hash table
	insert_entry(db, entry);

	// Maintain backward compatibility with list linkage
	entry->next = db->entry_list;
	db->entry_list = entry;

	return entry;
}

fs_entry * add_entry(fs_handles_db * db, filefoundinfo *fileinfo, uint32_t parent, uint32_t storage_id)
{
	fs_entry * entry;

	entry = search_entry(db, fileinfo, parent, storage_id);
	if( entry )
	{
		// entry already there...
		PRINT_DEBUG("add_entry : File already present (%s)",fileinfo->filename);
	}
	else
	{
		// add the entry
		PRINT_DEBUG("add_entry : File not present - add entry (%s)",fileinfo->filename);

		entry = alloc_entry( db, fileinfo, parent, storage_id);
	}

	return entry;
}

int scan_and_add_folder(fs_handles_db * db, char * base, uint32_t parent, uint32_t storage_id)
{
	fs_entry * entry;
	char * path;
	DIR* dir;
	int ret;
	filefoundinfo fileinfo;
	struct stat64 entrystat;

	PRINT_DEBUG("scan_and_add_folder : %s, Parent : 0x%.8X, Storage ID : 0x%.8X",base,parent,storage_id);

	dir = fs_find_first_file(base, &fileinfo);
	if( dir )
	{
		do
		{
			PRINT_DEBUG("---------------------");
			PRINT_DEBUG("File : %s",fileinfo.filename);
			PRINT_DEBUG("Size : 0x%"SIZEHEX,fileinfo.size);
			PRINT_DEBUG("IsDir: %d",fileinfo.isdirectory);
			PRINT_DEBUG("---------------------");

			if( strcmp(fileinfo.filename,"..") && strcmp(fileinfo.filename,".") && \
				(((mtp_ctx *)db->mtp_ctx)->usb_cfg.show_hidden_files || fileinfo.filename[0] != '.') )
			{
				add_entry(db, &fileinfo, parent, storage_id);
			}

		}while(fs_find_next_file(dir, base, &fileinfo));
		fs_find_close(dir);
	}

	// Scan the DB to find and remove deleted files...
	init_search_handle(db, parent, storage_id);
	do
	{
		entry = get_next_child_handle(db);
		if(entry)
		{
			path = build_full_path(db, mtp_get_storage_root(db->mtp_ctx, entry->storage_id), entry);

			// No path : symbolic link to a file located outside of the storage.
			ret = -1;
			if(path)
				ret = stat64(path, &entrystat);

			if(ret)
			{
				PRINT_DEBUG("scan_and_add_folder : discard entry %s - no path or stat error", entry->name);
				entry->flags |= ENTRY_IS_DELETED;
				if( entry->watch_descriptor != -1 )
				{
					inotify_handler_rmwatch( db->mtp_ctx, entry->watch_descriptor );
					entry->watch_descriptor = -1;
				}
			}
			else
			{
				entry->size = entrystat.st_size;
			}

			free(path);
		}
	}while(entry);

	if(dir)
		return 0;
	else
		return -1;
}

fs_entry * init_search_handle(fs_handles_db * db, uint32_t parent, uint32_t storage_id)
{
	db->search_entry = db->entry_list;
	db->handle_search = parent;
	db->storage_search = storage_id;

	return db->search_entry;
}

fs_entry * get_next_child_handle(fs_handles_db * db)
{
	fs_entry * entry_list;

	entry_list = db->search_entry;

	while( entry_list )
	{
		if( !( entry_list->flags & ENTRY_IS_DELETED ) && ( entry_list->parent == db->handle_search ) && ( entry_list->storage_id == db->storage_search ) && ( entry_list->handle != entry_list->parent ) )
		{
			db->search_entry = entry_list->next;

			return entry_list;
		}

		entry_list = entry_list->next;
	}

	db->search_entry = 0x00000000;

	return NULL;
}

fs_entry * get_entry_by_handle(fs_handles_db * db, uint32_t handle)
{
	uint32_t index = hash_function_handle(handle) % HASH_TABLE_SIZE;
	hash_node *node = &db->hash_table_by_handle[index];

	for (uint32_t i = 0; i < node->size; i++)
	{
		if( !(  node->entries[i]->flags & ENTRY_IS_DELETED ) && (  node->entries[i]->handle == handle ) )
		{
			if( mtp_get_storage_root(db->mtp_ctx,  node->entries[i]->storage_id) )
			{
				return  node->entries[i];
			}
		}
	}

	return NULL;
}

fs_entry * get_entry_by_handle_and_storageid(fs_handles_db * db, uint32_t handle, uint32_t storage_id)
{
	fs_entry * entry_list;

	entry_list = db->entry_list;

	while( entry_list )
	{
		if( !( entry_list->flags & ENTRY_IS_DELETED ) && ( entry_list->handle == handle ) && ( entry_list->storage_id == storage_id ) )
		{
			return entry_list;
		}
		entry_list = entry_list->next;
	}

	return NULL;
}

static int external_symlinks_allowed(fs_handles_db * db, uint32_t storage_id)
{
	uint32_t flags;

	flags = mtp_get_storage_flags(db->mtp_ctx, storage_id);

	return flags != 0xFFFFFFFF && ( flags & UMTP_STORAGE_EXTERNAL_SYMLINKS );
}

// Check that a resolved path is located in the storage (or that the storage allows external symlinks).
int is_path_in_storage(fs_handles_db * db, const char * root_path, const char * path, uint32_t storage_id)
{
	int root_path_len;

	if( !root_path || !path )
		return 0;

	root_path_len = strlen(root_path);

	// The prefix must end on a path component: "/data" does not contain "/data2".
	if( root_path_len && !strncmp(root_path, path, root_path_len) &&
		( root_path[root_path_len - 1] == '/' || path[root_path_len] == '/' || path[root_path_len] == '\0' ) )
		return 1;

	return external_symlinks_allowed(db, storage_id);
}

char * build_full_path(fs_handles_db * db,char * root_path,fs_entry * entry)
{
	int totallen,namelen;
	fs_entry * curentry;
	char *full_path;
	char *retpath;
	int full_path_offset;
	int root_path_len;
	int last_entry_len;

	full_path = NULL;

	if( !entry )
	{
		PRINT_ERROR("build_full_path : NULL entry !");
		return full_path;
	}

	curentry = entry;

	last_entry_len = 0;
	if(curentry->name)
		last_entry_len = strlen(curentry->name);

	totallen = 0;
	do
	{
		if(curentry->name)
			totallen += strlen(curentry->name);

		totallen++; // '/'

		if( curentry->parent && ( curentry->parent != 0xFFFFFFFF ) )
		{
			curentry = get_entry_by_handle(db, curentry->parent);
			if( !curentry )
			{
				// Never skip a missing parent : the path would point to another object.
				PRINT_DEBUG("build_full_path : Parent of %s not available anymore !", entry->name);
				return NULL;
			}
		}
		else
		{
			curentry = NULL;
		}

	}while( curentry );

	if(root_path)
	{
		root_path_len = strlen(root_path);
		totallen += root_path_len;
	}

	full_path = malloc(totallen+1);
	if( !full_path )
	{
		PRINT_ERROR("build_full_path : Path allocation error !");
		return NULL;
	}

	retpath = full_path;

	memset(full_path,0,totallen+1);
	full_path_offset = totallen;
	curentry = entry;

	do
	{
		if(curentry->name)
			namelen = strlen(curentry->name);
		else
			namelen = 0;

		full_path_offset -= namelen;

		if( namelen )
			memcpy(&full_path[full_path_offset],curentry->name,namelen);

		full_path_offset--;

		full_path[full_path_offset] = '/';

		if(curentry->parent && curentry->parent!=0xFFFFFFFF)
		{
			curentry = get_entry_by_handle(db, curentry->parent);
		}
		else
		{
			curentry = NULL;
		}
	}while(curentry);

	if(root_path)
	{
		memcpy(&full_path[0],root_path,root_path_len);
		retpath = realpath( full_path, NULL);

		if( !retpath )
		{
			if( errno == ENOENT)
			{
				// The final object probably doesn't exist yet...
				// Check the parent entry and concatenate the sanitized object name...
				int idx=strlen(full_path) - last_entry_len;
				if(idx>=0)
				{
					// Remove the non existant object
					full_path[idx] = 0;

					// And check the parent folder...
					char *realparentpath = realpath( full_path, NULL);
					if(realparentpath)
					{
						char * tmpstr;
						int len = strlen(realparentpath)+1+last_entry_len+1;

						tmpstr = malloc(len);
						if(tmpstr)
						{
							memset(tmpstr,0,len);
							strcpy(tmpstr,realparentpath);
							strcat(tmpstr,"/");
							idx = strlen(tmpstr);
							strcat(tmpstr,entry->name);

							if ( sanitize_name(&tmpstr[idx], last_entry_len) == 1 )
							{
								retpath = tmpstr;
							}
							else
							{
								free(tmpstr);
							}
						}

						free(realparentpath);
					}
				}
			}
			else
			{
				PRINT_ERROR("build_full_path : Null retpath ! [%s] (Src path : %s)" , strerror(errno) , full_path);
				retpath = NULL;
				free(full_path);

				return NULL;
			}
		}

		free(full_path);

		if( !retpath )
		{
			PRINT_ERROR("build_full_path : Can't resolve the object path !");
			return NULL;
		}

		if( !is_path_in_storage(db, root_path, retpath, entry->storage_id) )
		{
			// Different Storage root path ! System path traversal attempt ?
			PRINT_ERROR("build_full_path : Storage root folder mismatch !");
#ifdef DEBUG
			PRINT_DEBUG("build_full_path : Storage root folder mismatch ! : Storage root = %s Suspicious path = %s",root_path, retpath);
#endif
			free(retpath);
			retpath = NULL;
		}

	}

#ifdef DEBUG
	if(entry->name)
		PRINT_DEBUG("build_full_path : %s -> %s",entry->name, retpath);
#endif

	return retpath;
}

// Path of the object itself : unlike build_full_path, the last component is not resolved.
// Must be used for the operations done on the directory entry (delete, rename),
// otherwise they would be applied to the target of the symbolic links.
// Returns NULL for the storage root, which is not an object.
char * build_object_path(fs_handles_db * db, char * root_path, fs_entry * entry)
{
	fs_entry * parent;
	char * parent_path;
	char * path;
	int len;

	if( !root_path || !entry || !entry->handle || !entry->name )
		return NULL;

	if( !entry->name[0] || strchr(entry->name, '/') || !strcmp(entry->name, ".") || !strcmp(entry->name, "..") )
		return NULL;

	if( entry->parent && ( entry->parent != 0xFFFFFFFF ) )
	{
		parent = get_entry_by_handle(db, entry->parent);
		if( !parent )
			return NULL;

		// Resolved and checked against the storage root.
		parent_path = build_full_path(db, root_path, parent);
	}
	else
	{
		parent_path = realpath(root_path, NULL);
	}

	if( !parent_path )
		return NULL;

	len = strlen(parent_path) + 1 + strlen(entry->name) + 1;

	path = malloc(len);
	if( path )
		snprintf(path, len, "%s/%s", parent_path, entry->name);

	free(parent_path);

	return path;
}

// Pipes, sockets and devices : opening them can block forever or have side effects.
int is_special_file(const char * path)
{
	struct stat64 filestat;

	if( stat64(path, &filestat) )
		return 0;

	return !S_ISREG(filestat.st_mode) && !S_ISDIR(filestat.st_mode);
}

int entry_open(fs_handles_db * db, fs_entry * entry, int flags, mode_t mode)
{
	char * full_path;

	if (entry->file_descriptor != -1)
		return entry->file_descriptor;

	full_path = build_full_path(db,mtp_get_storage_root(db->mtp_ctx, entry->storage_id), entry);
	if( full_path )
	{
		if(!set_storage_giduid(db->mtp_ctx, entry->storage_id))
		{
			// full_path is already resolved : a remaining link is a dangling or a just swapped one.
			// O_NONBLOCK : no effect on the regular files, never block on a just swapped pipe.
			if( !is_special_file(full_path) )
				entry->file_descriptor = open(full_path, flags | O_NOFOLLOW | O_NONBLOCK, mode);
		}

		restore_giduid(db->mtp_ctx);

#ifdef DEBUG
		if( entry->file_descriptor == -1 )
			PRINT_DEBUG("entry_open : Can't open %s !",full_path);
#endif

		free(full_path);
	}

	return entry->file_descriptor;
}

int entry_read(fs_handles_db * db, fs_entry * entry, unsigned char * buffer_out, mtp_offset offset, mtp_size size)
{
	int totalread;

	if( entry->file_descriptor != -1 )
	{
		lseek64(entry->file_descriptor, offset, SEEK_SET);

		totalread = read( entry->file_descriptor, buffer_out, size );

		return totalread;
	}

	return 0;
}

void entry_close(fs_handles_db * db, fs_entry * entry)
{
	if(!entry || !db)
		return;

	if( entry->file_descriptor != -1 )
	{
		if (((mtp_ctx *)db->mtp_ctx)->sync_when_close)
			fsync(entry->file_descriptor);

		close(entry->file_descriptor);
	}
	entry->file_descriptor = -1;
}

fs_entry * get_entry_by_wd( fs_handles_db * db, int watch_descriptor, fs_entry * entry_list )
{
	if(!entry_list && db)
		entry_list = db->entry_list;

	while( entry_list )
	{
		if( !( entry_list->flags & ENTRY_IS_DELETED ) && ( entry_list->watch_descriptor == watch_descriptor ) )
		{
			return entry_list;
		}

		entry_list = entry_list->next;
	}

	return NULL;
}

fs_entry * get_entry_by_storageid( fs_handles_db * db, uint32_t storage_id, fs_entry * entry_list )
{
	if(!entry_list && db)
		entry_list = db->entry_list;

	while( entry_list )
	{
		if( !( entry_list->flags & ENTRY_IS_DELETED ) && ( entry_list->storage_id == storage_id ) )
		{
			return entry_list;
		}

		entry_list = entry_list->next;
	}

	return NULL;
}
