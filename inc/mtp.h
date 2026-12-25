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
 * @file   mtp.h
 * @brief  Main MTP protocol functions.
 * @author Jean-François DEL NERO <Jean-Francois.DELNERO@viveris.fr>
 */

#ifndef _INC_MTP_H_
#define _INC_MTP_H_

#include <signal.h>

extern volatile sig_atomic_t shutdown_requested;

#define MAX_STORAGE_NB 16
#define MAX_CFG_STRING_SIZE 512
#define MAX_EVENT_WRITERS 2 // inotify and msgqueue threads

#pragma pack(1)

typedef struct _MTP_PACKET_HEADER
{
	uint32_t length;
	uint16_t operation;
	uint16_t code;
	uint32_t tx_id;
}MTP_PACKET_HEADER;

#pragma pack()

#include "fs_handles_db.h"

typedef struct mtp_usb_cfg_
{
	uint16_t usb_vendor_id;
	uint16_t usb_product_id;
	uint8_t  usb_class;
	uint8_t  usb_subclass;
	uint8_t  usb_protocol;
	uint16_t usb_dev_version;
	uint16_t usb_max_packet_size;
	uint8_t  usb_functionfs_mode;

	char usb_device_path[MAX_CFG_STRING_SIZE + 1];
	char usb_endpoint_in[MAX_CFG_STRING_SIZE + 1];
	char usb_endpoint_out[MAX_CFG_STRING_SIZE + 1];
	char usb_endpoint_intin[MAX_CFG_STRING_SIZE + 1];

	char usb_string_manufacturer[MAX_CFG_STRING_SIZE + 1];
	char usb_string_product[MAX_CFG_STRING_SIZE + 1];
	char usb_string_serial[MAX_CFG_STRING_SIZE + 1];
	char usb_string_version[MAX_CFG_STRING_SIZE + 1];
	char usb_string_mtp_extensions[MAX_CFG_STRING_SIZE + 1];

	char usb_string_interface[MAX_CFG_STRING_SIZE + 1];

	char device_icon[MAX_CFG_STRING_SIZE + 1];

	char synchronization_partner[MAX_CFG_STRING_SIZE + 1];

	char battery_capacity[MAX_CFG_STRING_SIZE + 1];
	uint32_t perceived_device_type;

	int wait_connection;
	int loop_on_disconnect;

	int show_hidden_files;

	int val_umask;

}mtp_usb_cfg;

typedef struct mtp_storage_
{
	char * root_path;
	char * description;
	uint32_t storage_id;
	uint32_t flags;
	int uid;
	int gid;
}mtp_storage;

#define UMTP_STORAGE_EXTERNAL_SYMLINKS 0x00000020
#define UMTP_STORAGE_LOCKED      0x00000010
#define UMTP_STORAGE_LOCKABLE    0x00000008
#define UMTP_STORAGE_REMOVABLE   0x00000004
#define UMTP_STORAGE_NOTMOUNTED  0x00000002
#define UMTP_STORAGE_READONLY    0x00000001
#define UMTP_STORAGE_READWRITE   0x00000000

typedef struct mtp_ctx_
{
	uint32_t session_id;

	mtp_usb_cfg usb_cfg;

	void * usb_ctx;

	unsigned char * wrbuffer;
	int usb_wr_buffer_max_size;

	unsigned char * rdbuffer;
	unsigned char * rdbuffer2;
	int usb_rd_buffer_max_size;

	unsigned char * read_file_buffer;
	int read_file_buffer_size;

	uint32_t *temp_array;

	fs_handles_db * fs_db;

	uint32_t SendObjInfoHandle;
	mtp_size SendObjInfoSize;
	mtp_offset SendObjInfoOffset;

	// Response to send at the end of the data phase, if the operation was refused. 0 if none.
	uint32_t refused_response;

	uint32_t SetObjectPropValue_Handle;
	uint32_t SetObjectPropValue_PropCode;

	uint32_t max_packet_size;

	mtp_storage storages[MAX_STORAGE_NB];

	// Set to ask the inotify and msgqueue threads to exit.
	volatile int stop_threads;

	int inotify_fd;
	pthread_t inotify_thread;
	volatile int inotify_thread_running;
	pthread_mutexattr_t inotify_mutex_attr;
	// Protects fs_db (and all its entries) and the storages list, in all the threads.
	// Must not be held when calling mtp_push_event.
	pthread_mutex_t inotify_mutex;

	int msgqueue_id;
	pthread_t msgqueue_thread;
	volatile int msgqueue_thread_running;

	// Protects usb_ctx against its release while an event is being sent.
	pthread_mutex_t event_mutex;
	struct
	{
		int active;
		pthread_t thread;
	}event_writers[MAX_EVENT_WRITERS];

	int no_inotify;

	int sync_when_close;

	int uid,euid;
	int gid,egid;

	int default_uid;
	int default_gid;

	volatile int cancel_req;
	volatile int transferring_file_data;

	pthread_mutexattr_t cancel_mutex_attr;
	pthread_mutex_t cancel_mutex;

}mtp_ctx;

mtp_ctx * mtp_init_responder();

int  mtp_incoming_packet(mtp_ctx * ctx);
void mtp_set_usb_handle(mtp_ctx * ctx, void * handle, uint32_t max_packet_size);
void mtp_release_usb_handle(mtp_ctx * ctx);
void mtp_stop_thread(pthread_t thread, volatile int * running);

int mtp_load_config_file(mtp_ctx * context, const char * conffile);

uint32_t mtp_add_storage(mtp_ctx * ctx, char * path, char * description, int uid, int gid, uint32_t flags);
int mtp_remove_storage(mtp_ctx * ctx, char * name);
int mtp_get_storage_index_by_name(mtp_ctx * ctx, char * name);
int mtp_get_storage_index_by_id(mtp_ctx * ctx, uint32_t storage_id);
uint32_t mtp_get_storage_id_by_name(mtp_ctx * ctx, char * name);
char * mtp_get_storage_description(mtp_ctx * ctx, uint32_t storage_id);
char * mtp_get_storage_root(mtp_ctx * ctx, uint32_t storage_id);
uint32_t mtp_get_storage_flags(mtp_ctx * ctx, uint32_t storage_id);

int check_storage_access( mtp_ctx * ctx, uint32_t storage_id, int wraccess, uint32_t * response);
int check_handle_access( mtp_ctx * ctx, fs_entry * entry, uint32_t handle, int wraccess, uint32_t * response);

int mtp_push_event(mtp_ctx * ctx, uint32_t event, int nbparams, uint32_t * parameters );

void mtp_deinit_responder(mtp_ctx * ctx);

int build_response(mtp_ctx * ctx, uint32_t tx_id, uint16_t type, uint16_t status, void * buffer, int maxsize, void * datain,int size);
int check_and_send_USB_ZLP(mtp_ctx * ctx , int size);
int parse_incoming_dataset(mtp_ctx * ctx,void * datain,int size,uint32_t * newhandle, uint32_t parent_handle, uint32_t storage_id);

#define APP_VERSION "v1.10.2"

#endif
