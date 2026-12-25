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
 * @file   inotify.c
 * @brief  inotify file system events handler.
 * @author Jean-François DEL NERO <Jean-Francois.DELNERO@viveris.fr>
 */

#include "buildconf.h"

#include <inttypes.h>
#include <stdio.h>
#include <pthread.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>

#include "mtp.h"
#include "mtp_helpers.h"
#include "mtp_constant.h"
#include "mtp_datasets.h"

#include "usb_gadget_fct.h"
#include "fs_handles_db.h"
#include "inotify.h"
#include "logs_out.h"

#define INOTIFY_RD_BUF_SIZE ( 32*1024 )
#define MAX_PENDING_EVENTS 64

static int get_file_info(mtp_ctx * ctx, const struct inotify_event *event, fs_entry * entry, filefoundinfo * fileinfo, int deleted)
{
	char * path;
	char * tmp_path;

	if( entry && fileinfo )
	{
		PRINT_DEBUG( "Entry %x - %s", entry->handle, entry->name );

		path = build_full_path( ctx->fs_db, mtp_get_storage_root( ctx, entry->storage_id), entry);
		if( path )
		{
			tmp_path = malloc( strlen(path) + event->len + 3 );
			if( tmp_path )
			{
				strcpy( tmp_path, path );
				strcat( tmp_path, "/" );
				strncat( tmp_path, event->name, event->len );

				if( !deleted )
				{
					if( !fs_entry_stat( tmp_path, fileinfo ) )
					{
						// Already removed or dangling symlink : no valid name/type available.
						free( tmp_path );
						free( path );

						return 0;
					}
				}
				else
				{
					fileinfo->isdirectory = 0;
					fileinfo->size = 0;

					strncpy( fileinfo->filename, event->name, FS_HANDLE_MAX_FILENAME_SIZE );
					fileinfo->filename[FS_HANDLE_MAX_FILENAME_SIZE] = '\0';
				}

				free( tmp_path );
				free( path );

				return 1;
			}
			free( path );
		}
	}

	return 0;
}

// Check that a new file is not a symbolic link to a file located outside of the storage.
static int is_reachable_child(mtp_ctx * ctx, fs_entry * parent, const char * name)
{
	fs_entry child;
	char * path;

	memset( &child, 0, sizeof(child) );
	child.parent = parent->handle;
	child.storage_id = parent->storage_id;
	child.name = (char *)name;

	path = build_full_path( ctx->fs_db, mtp_get_storage_root( ctx, parent->storage_id ), &child );
	if( !path )
		return 0;

	free( path );

	return 1;
}

static void *inotify_gotsig(int sig, siginfo_t *info, void *ucontext)
{
	return NULL;
}

static void* inotify_thread(void* arg)
{
	mtp_ctx * ctx;
	int i, j, length;
	int nb_events;
	fs_entry * entry;
	fs_entry * deleted_entry;
	fs_entry * modified_entry;
	fs_entry * new_entry;
	fs_entry * old_entry;
	filefoundinfo fileinfo;
	char * path;
	uint32_t handle[MAX_PENDING_EVENTS];
	char inotify_buffer[INOTIFY_RD_BUF_SIZE] __attribute__ ((aligned(__alignof__(struct inotify_event))));
	const struct inotify_event *event;
	struct sigaction sa;

	prctl(PR_SET_NAME, (unsigned long) __func__);

	ctx = (mtp_ctx *)arg;

	sa.sa_handler = NULL;
	sa.sa_sigaction =  (void *)inotify_gotsig;
	sa.sa_flags = SA_SIGINFO;
	sigemptyset(&sa.sa_mask);

	if (sigaction(SIGUSR1, &sa, NULL) < 0)
	{
		goto exit_thread;
	}

	while ( !ctx->stop_threads )
	{
		memset(inotify_buffer,0,sizeof(inotify_buffer));

		length = read(ctx->inotify_fd, inotify_buffer, sizeof(inotify_buffer));

		if ( length >= 0 )
		{
#ifdef DEBUG
			if(!length)
				PRINT_DEBUG( "inotify_thread : Null sized packet ?");
#endif

			i = 0;
			while ( i < length && i < INOTIFY_RD_BUF_SIZE )
			{
				event = ( struct inotify_event * ) &inotify_buffer[ i ];

				// Sanity check to prevent possible buffer overrun/overflow.
				if ( event->len && (i + (( sizeof (struct inotify_event) ) + event->len) < sizeof(inotify_buffer)) )
				{
					if ( ( event->mask & IN_CREATE ) || ( event->mask & IN_MOVED_TO ) )
					{
						nb_events = 0;

						if ( pthread_mutex_lock( &ctx->inotify_mutex ) )
						{
							PRINT_ERROR( "inotify_thread - pthread_mutex_lock failure !");
							goto exit_thread;
						}

						// The same folder can be present in several storages.
						entry = NULL;
						do
						{
							entry = get_entry_by_wd( ctx->fs_db, event->wd, entry );
							if ( get_file_info( ctx, event, entry, &fileinfo, 0 ) )
							{
								old_entry = search_entry(ctx->fs_db, &fileinfo, entry->handle, entry->storage_id);
								if( !old_entry && !is_reachable_child(ctx, entry, event->name) )
								{
									PRINT_DEBUG( "inotify_thread (IN_CREATE): %s is outside of the storage, ignored", event->name );
								}
								else if( !old_entry )
								{
									// If the entry is not in the db, add it and trigger an MTP_EVENT_OBJECT_ADDED event
									new_entry = add_entry( ctx->fs_db, &fileinfo, entry->handle, entry->storage_id );
									if( new_entry )
									{
										// Send an "ObjectAdded" (0x4002) MTP event message with the entry handle.
										if( nb_events < MAX_PENDING_EVENTS )
											handle[nb_events++] = new_entry->handle;

										PRINT_DEBUG( "inotify_thread (IN_CREATE): Entry %s created (Handle 0x%.8X)", event->name, new_entry->handle );
									}
									else
									{
										PRINT_DEBUG( "inotify_thread (IN_CREATE): Entry %s creation failure !", event->name );
									}
								}
								else
								{
									PRINT_DEBUG( "inotify_thread (IN_CREATE): Entry %s already in the db ! (Handle 0x%.8X)", event->name, old_entry->handle );
								}
							}
							else
							{
								PRINT_DEBUG( "inotify_thread (IN_CREATE): Watch point descriptor not found in the db ! (Descriptor 0x%.8X)", event->wd );
							}

							if(entry)
							{
								entry = entry->next;
							}
						}while(entry);

						pthread_mutex_unlock( &ctx->inotify_mutex );

						for( j = 0; j < nb_events; j++ )
							mtp_push_event( ctx, MTP_EVENT_OBJECT_ADDED, 1, &handle[j] );
					}

					if ( event->mask & IN_MODIFY )
					{
						nb_events = 0;

						if ( pthread_mutex_lock( &ctx->inotify_mutex ) )
						{
							PRINT_ERROR( "inotify_thread - pthread_mutex_lock failure !");
							goto exit_thread;
						}

						// The same folder can be present in several storages.
						entry = NULL;
						do
						{
							entry = get_entry_by_wd( ctx->fs_db, event->wd, entry );
							if ( get_file_info( ctx, event, entry, &fileinfo, 1 ) )
							{
								modified_entry = search_entry(ctx->fs_db, &fileinfo, entry->handle, entry->storage_id);
								if( modified_entry )
								{
									path = build_full_path( ctx->fs_db, mtp_get_storage_root( ctx, modified_entry->storage_id ), modified_entry );
									if( path )
									{
										if( fs_entry_stat( path, &fileinfo ) && !fileinfo.isdirectory )
											modified_entry->size = fileinfo.size;

										free( path );
									}

									// Send an "ObjectInfoChanged" (0x4007) MTP event message with the entry handle.
									if( nb_events < MAX_PENDING_EVENTS )
										handle[nb_events++] = modified_entry->handle;

									PRINT_DEBUG( "inotify_thread (IN_MODIFY): Entry %s modified (Handle 0x%.8X)", event->name, modified_entry->handle);
								}
							}
							else
							{
								PRINT_DEBUG( "inotify_thread (IN_MODIFY): Watch point descriptor not found in the db ! (Descriptor 0x%.8X)", event->wd );
							}

							if(entry)
							{
								entry = entry->next;
							}
						}while(entry);

						pthread_mutex_unlock( &ctx->inotify_mutex );

						for( j = 0; j < nb_events; j++ )
							mtp_push_event( ctx, MTP_EVENT_OBJECT_INFO_CHANGED, 1, &handle[j] );
					}

					if ( ( event->mask & IN_DELETE ) || ( event->mask & IN_MOVED_FROM ) )
					{
						nb_events = 0;

						if ( pthread_mutex_lock( &ctx->inotify_mutex ) )
						{
							PRINT_ERROR( "inotify_thread - pthread_mutex_lock failure !");
							goto exit_thread;
						}

						// The same folder can be present in several storages.
						entry = NULL;
						do
						{
							entry = get_entry_by_wd( ctx->fs_db, event->wd, entry );
							if ( get_file_info( ctx, event, entry, &fileinfo, 1 ) )
							{
								deleted_entry = search_entry(ctx->fs_db, &fileinfo, entry->handle, entry->storage_id);
								if( deleted_entry )
								{
									deleted_entry->flags |= ENTRY_IS_DELETED;
									if( deleted_entry->watch_descriptor != -1 )
									{
										inotify_handler_rmwatch( ctx, deleted_entry->watch_descriptor );
										deleted_entry->watch_descriptor = -1;
									}

									// Send an "ObjectRemoved" (0x4003) MTP event message with the entry handle.
									if( nb_events < MAX_PENDING_EVENTS )
										handle[nb_events++] = deleted_entry->handle;

									PRINT_DEBUG( "inotify_thread (IN_DELETE): Entry %s deleted (Handle 0x%.8X)", event->name, deleted_entry->handle);
								}
							}
							else
							{
								PRINT_DEBUG( "inotify_thread (IN_DELETE): Watch point descriptor not found in the db ! (Descriptor 0x%.8X)", event->wd );
							}

							if(entry)
							{
								entry = entry->next;
							}
						}while(entry);

						pthread_mutex_unlock( &ctx->inotify_mutex );

						for( j = 0; j < nb_events; j++ )
							mtp_push_event( ctx, MTP_EVENT_OBJECT_REMOVED, 1, &handle[j] );
					}
				}

				i +=  (( sizeof (struct inotify_event) ) + event->len);
			}
		}
		else
		{
			if ( errno == EINTR )
				continue;

			PRINT_DEBUG( "inotify_thread : read error %d",length );
			break;
		}
	}

exit_thread:
	ctx->inotify_thread_running = 0;

	return NULL;
}

int inotify_handler_init( mtp_ctx * ctx )
{
	if( ctx )
	{
		ctx->inotify_fd = inotify_init1(0x00);

		PRINT_DEBUG("init_inotify_handler : inotify_fd = %d", ctx->inotify_fd);

		if( ctx->inotify_fd == -1 )
			return 0;

		ctx->inotify_thread_running = 1;
		if( pthread_create(&ctx->inotify_thread, NULL, inotify_thread, ctx) )
		{
			PRINT_ERROR("init_inotify_handler : Thread creation failed !");

			ctx->inotify_thread_running = 0;
			close( ctx->inotify_fd );
			ctx->inotify_fd = -1;

			return 0;
		}

		return 1;
	}

	return 0;
}

int inotify_handler_deinit( mtp_ctx * ctx )
{
	if( ctx )
	{
		if( ctx->inotify_fd != -1 )
		{
			mtp_stop_thread( ctx->inotify_thread, &ctx->inotify_thread_running );
			close( ctx->inotify_fd );
			ctx->inotify_fd = -1;
		}

		return 1;
	}

	return 0;
}

int inotify_handler_addwatch( mtp_ctx * ctx, char * path )
{
	if( ctx->inotify_fd != -1 )
	{
		if( !ctx->no_inotify )
		{
			return inotify_add_watch( ctx->inotify_fd, path, IN_CREATE | IN_DELETE | IN_MODIFY | IN_MOVED_FROM | IN_MOVED_TO );
		}
	}

	return -1;
}

int inotify_handler_rmwatch( mtp_ctx * ctx, int wd )
{
	if( ctx->inotify_fd != -1 && wd != -1 )
	{
		return inotify_rm_watch( ctx->inotify_fd, wd );
	}

	return -1;
}
