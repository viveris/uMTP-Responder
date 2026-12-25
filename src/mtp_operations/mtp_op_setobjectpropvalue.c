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
 * @file   mtp_op_setobjectpropvalue.c
 * @brief  set object prop value operation.
 * @author Jean-François DEL NERO <Jean-Francois.DELNERO@viveris.fr>
 */

#include "buildconf.h"

#include <pthread.h>
#include <inttypes.h>

#include "logs_out.h"

#include "mtp.h"
#include "mtp_helpers.h"
#include "mtp_constant.h"
#include "mtp_properties.h"
#include "mtp_operations.h"

// Check that the received string is complete and ends with its terminator.
// The buffer still contains the previous data after it : they must not be used.
static int is_string_complete(MTP_PACKET_HEADER * mtp_packet_hdr, int size)
{
	int ofs,len;

	ofs = sizeof(MTP_PACKET_HEADER);

	if( size < ofs + 1 )
		return 0;

	len = peek(mtp_packet_hdr, ofs, 1);    // Number of characters, with the terminator
	ofs++;

	if( !len || size < ofs + len * 2 )
		return 0;

	return peek(mtp_packet_hdr, ofs + (len - 1) * 2, 2) == 0;
}

uint32_t mtp_op_SetObjectPropValue(mtp_ctx * ctx,MTP_PACKET_HEADER * mtp_packet_hdr, int * size,uint32_t * ret_params, int * ret_params_size)
{
	uint32_t response_code;

	if(!ctx->fs_db)
		return MTP_RESPONSE_SESSION_NOT_OPEN;

	switch(mtp_packet_hdr->operation)
	{
		case MTP_CONTAINER_TYPE_COMMAND:

			ctx->SetObjectPropValue_Handle = peek(mtp_packet_hdr, sizeof(MTP_PACKET_HEADER), 4);  // Get param 1 - handle
			ctx->SetObjectPropValue_PropCode = peek(mtp_packet_hdr, sizeof(MTP_PACKET_HEADER) + 4, 4); // Get param 2 - PropCode

			// no response to send, wait for the data...
			response_code = MTP_RESPONSE_NO_RESPONSE;
		break;

		case MTP_CONTAINER_TYPE_DATA:

			if( ctx->SetObjectPropValue_Handle != 0xFFFFFFFF &&
				ctx->SetObjectPropValue_PropCode == MTP_PROPERTY_OBJECT_FILE_NAME &&
				!is_string_complete(mtp_packet_hdr, *size) )
			{
				ctx->SetObjectPropValue_Handle = 0xFFFFFFFF;
				return MTP_RESPONSE_INVALID_DATASET;
			}

			// Held during the rename too : the inotify thread must see the updated entry.
			if( pthread_mutex_lock( &ctx->inotify_mutex ) )
				return MTP_RESPONSE_GENERAL_ERROR;

			response_code = setObjectPropValue(ctx, mtp_packet_hdr, ctx->SetObjectPropValue_Handle, ctx->SetObjectPropValue_PropCode);

			pthread_mutex_unlock( &ctx->inotify_mutex );

			ctx->SetObjectPropValue_Handle = 0xFFFFFFFF;
		break;

		default:
			response_code = MTP_RESPONSE_OPERATION_NOT_SUPPORTED;
		break;
	}

	return response_code;
}
