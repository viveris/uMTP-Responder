#include <mqueue.h>

#define MSGQUEUE_ALREADY_RUNNING -3

int msgqueue_handler_init( mtp_ctx * ctx );
int msgqueue_handler_deinit( mtp_ctx * ctx );

mqd_t get_message_queue(int create);

int send_message_queue( char * message );
