project('uMTP-Responder', 'c',
	version: run_command('sed', '-n', 's/^#define APP_VERSION "v\\(.*\\)"/\\1/p', 'inc/mtp.h', check: true).stdout().strip(),
	default_options: ['buildtype=release', 'warning_level=1'],
)

cc = meson.get_compiler('c')

deps = [
	dependency('threads'),
	cc.find_library('rt', required: false),
]

if get_option('buildtype') == 'debug'
	add_project_arguments('-DDEBUG', language: 'c')
endif

if get_option('systemd')
	add_project_arguments('-DSYSTEMD_NOTIFY', language: 'c')
	deps += dependency('libsystemd')
endif

if get_option('use_syslog')
	add_project_arguments('-DUSE_SYSLOG', language: 'c')
endif

if get_option('old_functionfs_descriptors')
	add_project_arguments('-DOLD_FUNCTIONFS_DESCRIPTORS', language: 'c')
endif

if get_option('usb_ss_support')
	add_project_arguments('-DCONFIG_USB_SS_SUPPORT=1', language: 'c')
endif

sources = files(
	'src/fs_handles_db.c',
	'src/hash_utils.c',
	'src/inotify.c',
	'src/logs_out.c',
	'src/msgqueue.c',
	'src/mtp.c',
	'src/mtp_cfg.c',
	'src/mtp_constant_strings.c',
	'src/mtp_datasets.c',
	'src/mtp_helpers.c',
	'src/mtp_operations/mtp_op_begineditobject.c',
	'src/mtp_operations/mtp_op_closesession.c',
	'src/mtp_operations/mtp_op_deleteobject.c',
	'src/mtp_operations/mtp_op_endeditobject.c',
	'src/mtp_operations/mtp_op_getdeviceinfos.c',
	'src/mtp_operations/mtp_op_getdevicepropdesc.c',
	'src/mtp_operations/mtp_op_getdevicepropvalue.c',
	'src/mtp_operations/mtp_op_getobject.c',
	'src/mtp_operations/mtp_op_getobjecthandles.c',
	'src/mtp_operations/mtp_op_getobjectinfo.c',
	'src/mtp_operations/mtp_op_getobjectpropdesc.c',
	'src/mtp_operations/mtp_op_getobjectproplist.c',
	'src/mtp_operations/mtp_op_getobjectpropssupported.c',
	'src/mtp_operations/mtp_op_getobjectpropvalue.c',
	'src/mtp_operations/mtp_op_getobjectreferences.c',
	'src/mtp_operations/mtp_op_getpartialobject.c',
	'src/mtp_operations/mtp_op_getstorageids.c',
	'src/mtp_operations/mtp_op_getstorageinfo.c',
	'src/mtp_operations/mtp_op_opensession.c',
	'src/mtp_operations/mtp_op_sendobject.c',
	'src/mtp_operations/mtp_op_sendobjectinfo.c',
	'src/mtp_operations/mtp_op_setobjectpropvalue.c',
	'src/mtp_operations/mtp_op_truncateobject.c',
	'src/mtp_operations/mtp_ops_helpers.c',
	'src/mtp_properties.c',
	'src/mtp_sanitize.c',
	'src/mtp_support_def.c',
	'src/umtprd.c',
	'src/usb_gadget.c',
	'src/usbstring.c',
)

executable('umtprd', sources,
	include_directories: 'inc',
	dependencies: deps,
	install: true,
)
