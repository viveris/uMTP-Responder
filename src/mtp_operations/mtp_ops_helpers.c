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
 * @file   mtp_ops_helpers.c
 * @brief  mtp operations helpers
 * @author Jean-François DEL NERO <Jean-Francois.DELNERO@viveris.fr>
 */

#include "buildconf.h"

#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "mtp.h"
#include "mtp_helpers.h"
#include "mtp_constant.h"
#include "mtp_operations.h"
#include "usb_gadget_fct.h"
#include "inotify.h"

#include "logs_out.h"

// Load a page of the file into the read buffer. "needed" is the number of bytes that will be used.
// The missing bytes are zeroed : the buffer may still contain the data of another file.
// Returns 0 on success, -1 if some data are missing (file truncated or read error).
static int load_file_page( mtp_ctx * ctx, fs_entry * entry, mtp_offset page_offset, mtp_size needed )
{
	int total,ret;

	if( needed > ctx->read_file_buffer_size )
		needed = ctx->read_file_buffer_size;

	total = 0;
	while( total < needed )
	{
		ret = entry_read(ctx->fs_db, entry, &ctx->read_file_buffer[total], page_offset + total, ctx->read_file_buffer_size - total);
		if( ret <= 0 )
			break;

		total += ret;
	}

	if( total < needed )
	{
		memset(&ctx->read_file_buffer[total], 0, needed - total);
		return -1;
	}

	return 0;
}

mtp_size send_file_data( mtp_ctx * ctx, fs_entry * entry,mtp_offset offset, mtp_size maxsize )
{
	mtp_size actualsize;
	mtp_size j;
	int ofs;
	mtp_size blocksize;
	mtp_size ContainerLength;
	int file,data_missing;
	struct stat64 filestat;
	mtp_offset buf_index;
	int io_buffer_index;
	int first_part_size;
	unsigned char * usb_buffer_ptr;

	if( !ctx->read_file_buffer )
	{
		ctx->read_file_buffer = malloc( ctx->read_file_buffer_size );
		if(!ctx->read_file_buffer)
			return -1;

		memset(ctx->read_file_buffer, 0, ctx->read_file_buffer_size);
	}

	usb_buffer_ptr = NULL;

	buf_index = -1;
	data_missing = 0;

	file = entry_open(ctx->fs_db, entry, O_RDONLY | O_LARGEFILE, 0);
	if( file == -1 )
		return -1;

	// The size known by the database may be outdated.
	if( fstat64(file, &filestat) || S_ISDIR(filestat.st_mode) )
	{
		entry_close( ctx->fs_db, entry );
		return -1;
	}

	entry->size = filestat.st_size;

	if( offset < 0 || offset >= entry->size )
	{
		actualsize = 0;
	}
	else
	{
		if( maxsize > entry->size - offset )
			actualsize = entry->size - offset;
		else
			actualsize = maxsize;
	}

	if( (sizeof(MTP_PACKET_HEADER) + actualsize) >= (mtp_size)(0x100000000) )
		ContainerLength = 0xFFFFFFFF;
	else
		ContainerLength = sizeof(MTP_PACKET_HEADER) + actualsize;

	poke32(ctx->wrbuffer, 0, ctx->usb_wr_buffer_max_size, ContainerLength);

	ofs = sizeof(MTP_PACKET_HEADER);

	PRINT_DEBUG("send_file_data : Offset 0x%"SIZEHEX" - Maxsize 0x%"SIZEHEX" - Size 0x%"SIZEHEX" - ActualSize 0x%"SIZEHEX, offset,maxsize,entry->size,actualsize);

	ctx->transferring_file_data = 1;

	j = 0;
	do
	{
		if((j + ((mtp_size)(ctx->usb_wr_buffer_max_size) - ofs)) < actualsize)
			blocksize = ((mtp_size)(ctx->usb_wr_buffer_max_size) - ofs);
		else
			blocksize = actualsize - j;

		// Is the target page loaded ? (Nothing to load for an empty answer)
		if( blocksize && buf_index != ((offset + j) & ~((mtp_offset)(ctx->read_file_buffer_size-1))) )
		{
			buf_index = ((offset + j) & ~((mtp_offset)(ctx->read_file_buffer_size-1)));

			// On error continue with zeros : the length is already announced to the host.
			if( load_file_page(ctx, entry, buf_index, offset + actualsize - buf_index) )
				data_missing = 1;
		}

		io_buffer_index = (offset + j) & (mtp_offset)(ctx->read_file_buffer_size-1);

		// Is a new page needed ?
		if( io_buffer_index + blocksize < ctx->read_file_buffer_size )
		{
			// No, just use the io buffer

			if( !ofs )
			{
				// Use the I/O buffer directly
				usb_buffer_ptr = (unsigned char *)&ctx->read_file_buffer[io_buffer_index];
			}
			else
			{
				memcpy(&ctx->wrbuffer[ofs], &ctx->read_file_buffer[io_buffer_index], blocksize );
				usb_buffer_ptr = (unsigned char *)&ctx->wrbuffer[0];
			}
		}
		else
		{
			// Yes, new page needed. Get the first part in the io buffer and the load a new page to get the remaining data.
			first_part_size = blocksize - ( ( io_buffer_index + blocksize ) - (mtp_size)ctx->read_file_buffer_size);

			memcpy(&ctx->wrbuffer[ofs], &ctx->read_file_buffer[io_buffer_index], first_part_size  );

			buf_index += (mtp_offset)ctx->read_file_buffer_size;
			if( load_file_page(ctx, entry, buf_index, offset + actualsize - buf_index) )
				data_missing = 1;

			memcpy(&ctx->wrbuffer[ofs + first_part_size], &ctx->read_file_buffer[0], blocksize - first_part_size );

			usb_buffer_ptr = (unsigned char *)&ctx->wrbuffer[0];
		}

		j   += blocksize;
		ofs += blocksize;

		PRINT_DEBUG("---> 0x%"SIZEHEX" (0x%X)",j,ofs);

		if( !ctx->cancel_req )
		{

			write_usb(ctx->usb_ctx, EP_DESCRIPTOR_IN, usb_buffer_ptr, ofs);

		}

		ofs = 0;

	}while( j < actualsize && !ctx->cancel_req );

	ctx->transferring_file_data = 0;

	entry_close( ctx->fs_db, entry );

	if( !pthread_mutex_lock( &ctx->cancel_mutex ) )
	{
		if( ctx->cancel_req )
		{
			PRINT_DEBUG("send_file_data : Cancelled ! Aborted...");

			// Force a ZLP
			//check_and_send_USB_ZLP(ctx , ctx->max_packet_size );

			actualsize = -2;
			ctx->cancel_req = 0;
		}
		else
		{
			PRINT_DEBUG("send_file_data : Full transfer done !");

			check_and_send_USB_ZLP(ctx , sizeof(MTP_PACKET_HEADER) + actualsize );

			if( data_missing )
			{
				PRINT_ERROR("send_file_data : %s : file truncated or read error during the transfer !", entry->name);
				actualsize = -1;
			}
		}

		pthread_mutex_unlock( &ctx->cancel_mutex );
	}

	return actualsize;
}

static int is_symlink(const char * path)
{
	struct stat64 st;

	return !lstat64(path, &st) && S_ISLNK(st.st_mode);
}

int delete_db_tree(mtp_ctx * ctx, fs_entry * entry, int depth)
{
	int fcnt,tmp_fcnt;
	fs_entry * entry_tmp;
	fs_entry * next_entry;
	char * path;

	fcnt = 0;

	init_search_handle(ctx->fs_db, entry->handle, entry->storage_id);

	entry_tmp = get_next_child_handle(ctx->fs_db);
	while(entry_tmp)
	{
		if(!(entry_tmp->flags & ENTRY_IS_DELETED))
		{
			path = build_object_path(ctx->fs_db, mtp_get_storage_root(ctx, entry_tmp->storage_id), entry_tmp);

			// Don't enter the symbolic links : only the link itself must be removed.
			if( (entry_tmp->flags & ENTRY_IS_DIR) && !( path && is_symlink(path) ) )
			{
				// enter the subdir
				if( depth < 64 )
				{
					// The search state is shared : save and restore it around the recursive call.
					next_entry = ctx->fs_db->search_entry;

					tmp_fcnt = delete_db_tree( ctx, entry_tmp, depth + 1 );

					init_search_handle(ctx->fs_db, entry->handle, entry->storage_id);
					ctx->fs_db->search_entry = next_entry;
				}
				else
					tmp_fcnt = 1;

				if( !tmp_fcnt )
				{
					// try to remove the folder and all subdirs and files (unregistered files and folders included)
					if (path)
					{
						if( fs_remove_tree( path ) )
							fcnt++;
						else
							entry_tmp->flags |= ENTRY_IS_DELETED;
					}
					else
						fcnt++;
				}

				fcnt += tmp_fcnt;
			}
			else
			{
				// File or symbolic link
				if (path)
				{
					if( remove(path) )
						fcnt++;
					else
						entry_tmp->flags |= ENTRY_IS_DELETED;
				}
				else
					fcnt++;
			}

			free(path);
		}

		entry_tmp = get_next_child_handle(ctx->fs_db);
	}

	return fcnt;
}

int delete_tree(mtp_ctx * ctx,uint32_t handle)
{
	int ret,cnt;
	fs_entry * entry;

	char * path;
	ret = -1;

	entry = get_entry_by_handle(ctx->fs_db, handle);
	if(entry)
	{
		path = build_object_path(ctx->fs_db, mtp_get_storage_root(ctx, entry->storage_id), entry);
		if (path)
		{
			if( (entry->flags & ENTRY_IS_DIR) && !is_symlink(path) )
			{
				// Remove all childs in the database
				cnt = delete_db_tree(ctx, entry, 0);
				if(!cnt)
				{
					ret = fs_remove_tree( path );
					if( !ret )
					{
						entry->flags |= ENTRY_IS_DELETED;
						if( entry->watch_descriptor != -1 )
						{
							inotify_handler_rmwatch( ctx, entry->watch_descriptor );
							entry->watch_descriptor = -1;
						}
					}
					else
					{
						ret = -1;
					}
				}
				else
				{
					ret = -1;
				}
			}
			else
			{
				ret = remove(path);
				if(!ret)
				{
					entry->flags |= ENTRY_IS_DELETED;
					if( entry->watch_descriptor != -1 )
					{
						inotify_handler_rmwatch( ctx, entry->watch_descriptor );
						entry->watch_descriptor = -1;
					}
				}
			}

			free(path);
		}
	}

	return ret;
}

int umount_store(mtp_ctx * ctx, int store_index, int update_flag)
{
	fs_entry * entry;

	if(store_index >= 0 && store_index < MAX_STORAGE_NB )
	{
		if( ctx->storages[store_index].root_path )
		{
			entry = NULL;
			do
			{
				entry = get_entry_by_storageid( ctx->fs_db, ctx->storages[store_index].storage_id, entry );
				if(entry)
				{
					entry->flags |= ENTRY_IS_DELETED;
					if( entry->watch_descriptor != -1 )
					{
						inotify_handler_rmwatch( ctx, entry->watch_descriptor );
						entry->watch_descriptor = -1;
					}
					entry = entry->next;
				}
			}while(entry);

			if( update_flag )
				ctx->storages[store_index].flags |= UMTP_STORAGE_NOTMOUNTED;
		}
	}

	return 0;
}

int mount_store(mtp_ctx * ctx, int store_index, int update_flag)
{
	if(store_index >= 0 && store_index < MAX_STORAGE_NB )
	{
		if( ctx->storages[store_index].root_path )
		{
			// umount_store (unmount or lock) drops all the storage entries, including its root.
			if( ctx->fs_db && !get_entry_by_handle_and_storageid(ctx->fs_db, 0x00000000, ctx->storages[store_index].storage_id) )
			{
				alloc_root_entry(ctx->fs_db, ctx->storages[store_index].storage_id);
			}

			if( update_flag )
				ctx->storages[store_index].flags &= ~UMTP_STORAGE_NOTMOUNTED;
		}
	}

	return 0;
}
