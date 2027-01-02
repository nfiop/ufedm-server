/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 Liav A
 */

#include "server/endpoint.h"
#include "server.h"
#include "server/platform/platform.h"
#include "server/protocol.h"
#include "server/version.h"

#include "common/logger.h"
#include "common/parse_int.h"

/* Imported from libufedmd */
#include "config/file_parser.h"
#include "config/return_codes.h"
#include "pipeline/standard_pipeline.h"
#include "ufedmd-common/array.h"
#include "ufedmd-common/byte_buffer.h"
#include "ufedmd-common/macros.h"
#include "ufedmd_return_codes.h"

/* Imported from QCBOR */
#include "qcbor/qcbor.h"

#define ENDPOINT_HAS_NO_OUTPUT(__bufp, __lenp)                                 \
	UNUSED(__bufp);                                                        \
	UNUSED(__lenp)

static inline void mark_job_completed(job_t *job, uint8_t *buf, size_t buf_len,
    unsigned http_response_code, http_output_content_type_t output_content_type)
{
	job->result = buf;
	job->result_len = buf_len;
	job->http_response_code = http_response_code;
	job->output_content_type = output_content_type;
}

typedef int (*cmd_parse_func_t)(
    struct imnand_request *r, size_t parameter_idx, const char *parameter);

typedef errno_t (*cmd_work_func_t)(request_t *r, char8_t **buf,
    size_t *buf_size, struct errno_message_buf *errno_buf);

#define REMAINING_PARAMETERS(__params_count, __current_idx)                    \
	(__params_count - 1 - __current_idx)

static int imnand_protocol_cmd_with_bus_locator_and_slot_id(
    struct imnand_request *r, size_t parameter_idx, const char *parameter)
{
	static size_t params_count = 3;
	if (parameter_idx == 0) {
		if (parse_decimal_u8(parameter, &r->bus_id_locator.bus_type) <
		    0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 1) {
		if (parse_decimal_u64(parameter, &r->bus_id_locator.bus_num) <
		    0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 2) {
		if (parse_decimal_u64(parameter, &r->slot_idx) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	return 0;
}

static int imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid(
    struct imnand_request *r, size_t parameter_idx, const char *parameter)
{
	static size_t params_count = 4;
	if (parameter_idx == 0) {
		if (parse_decimal_u8(parameter, &r->bus_id_locator.bus_type) <
		    0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 1) {
		if (parse_decimal_u64(parameter, &r->bus_id_locator.bus_num) <
		    0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 2) {
		if (parse_decimal_u64(parameter, &r->slot_idx) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 3) {
		if (string_to_uuid_v4(
			parameter, strlen(parameter), &r->dev_uuid) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	return 0;
}

static int imnand_protocol_cmd_authenticated_with_bus_locator_and_slot_id(
    struct imnand_request *r, size_t parameter_idx, const char *parameter)
{
	int remaining;

	if (parameter_idx == 4) {
		if (string_to_uuid_v4(
			parameter, strlen(parameter), &r->cookie) < 0)
			return -1;
		return 0;
	}

	remaining = imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid(
	    r, parameter_idx, parameter);

	/* The cookie comes after everything else */
	return remaining < 0 ? remaining : remaining + 1;
}

static int
imnand_protocol_cmd_authenticated_with_bus_locator_and_slot_id_and_item_id(
    struct imnand_request *r, size_t parameter_idx, const char *parameter)
{
	static size_t params_count = 6;
	if (parameter_idx == 0) {
		if (parse_decimal_u8(parameter, &r->bus_id_locator.bus_type) <
		    0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 1) {
		if (parse_decimal_u64(parameter, &r->bus_id_locator.bus_num) <
		    0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 2) {
		if (parse_decimal_u64(parameter, &r->slot_idx) < 0)
			return -1;
		if (r->bus_id_locator.bus_type >= __NAND_BUS_TYPE_MAX)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 3) {
		if (string_to_uuid_v4(
			parameter, strlen(parameter), &r->dev_uuid) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 4) {
		if (string_to_uuid_v4(
			parameter, strlen(parameter), &r->cookie) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	if (parameter_idx == 5) {
		if (parse_decimal_u64(parameter, &r->index) < 0)
			return -1;
		return REMAINING_PARAMETERS(params_count, parameter_idx);
	}

	return 0;
}

static errno_t ping_cmd(request_t *r, char8_t **buf, size_t *buf_size,
    struct errno_message_buf *errno_buf)
{
	errno_t rc;
	int formatted_len;
	char tmp_buf[MAX_NAME_LEN];

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len == 0, errno_buf, EINVAL, l_exit);

	formatted_len = snprintf(tmp_buf, sizeof(tmp_buf), VERSION_STRING "\n",
	    VERSION_PROGRAM_NAME, VERSION_MAJOR_NUM, VERSION_SUBMAJOR_NUM,
	    VERSION_MINOR_NUM);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    !(formatted_len < 0), errno_buf, ENOSPC, l_exit);

	*buf = (char8_t *)strdup(tmp_buf);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    *buf != NULL, errno_buf, ENOMEM, l_exit);
	*buf_size = formatted_len;
	return 0;
l_exit:
	return rc;
}

static errno_t query_platform_cmd(request_t *r, char8_t **buf, size_t *buf_size,
    struct errno_message_buf *errno_buf)
{
	errno_t rc;
	int formatted_len;
	char tmp_buf[MAX_NAME_LEN];

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len == 0, errno_buf, EINVAL, l_exit);

	formatted_len = snprintf(tmp_buf, sizeof(tmp_buf), "%s %s %zu-bit\n",
	    GLOBAL_PLATFORM_FIELD(os_name),
	    GLOBAL_PLATFORM_FIELD(cpu_arch_name),
	    GLOBAL_PLATFORM_FIELD(os_bitness));
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    !(formatted_len < 0), errno_buf, ENOSPC, l_exit);

	*buf = (char8_t *)strdup(tmp_buf);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    *buf != NULL, errno_buf, ENOMEM, l_exit);
	*buf_size = formatted_len;
	return 0;
l_exit:
	return rc;
}

static errno_t query_devices_cmd(request_t *r, char8_t **buf, size_t *buf_size,
    struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct byte_buffer tmpbuf;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len == 0, errno_buf, EINVAL, l_exit);

	rc = GLOBAL_PLATFORM_ENCODE_DEVICES_MAP(&tmpbuf);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO_AND_MESSAGE(rc, errno_buf, l_exit);

	*buf_size = tmpbuf.length;
	*buf = tmpbuf.buf;
	return 0;
l_exit:
	return rc;
}

struct query_device_cmd_context {
	idx_t slot_idx;
	struct byte_buffer outbuf;
};

static void encode_device_object_locked(
    QCBOREncodeContext *ctx, const struct nand_device *device, idx_t slot_idx)
{
	QCBOREncode_OpenMap(ctx);
	nand_device_encode_to_qcbor_map(ctx, device, slot_idx, true);
	/* Close the nested object */
	QCBOREncode_CloseMap(ctx);
}

static errno_t query_device_on_find(
    const struct nand_device *device, void *udata)
{
	errno_t rc;
	QCBOREncodeContext ctx;
	struct query_device_cmd_context *context = udata;
	struct byte_buffer *outbuf = &context->outbuf;
	QCBORError err;
	size_t required_size = 0;
	UsefulBufC encoded;
	UsefulBuf output;

	outbuf->buf = NULL;
	outbuf->length = 0;

	/* First pass - calculate a size */
	QCBOREncode_Init(&ctx, SizeCalculateUsefulBuf);

	encode_device_object_locked(&ctx, device, context->slot_idx);
	err = QCBOREncode_FinishGetSize(&ctx, &required_size);
	// FIXME: Is this errno correct?
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(
	    err == QCBOR_SUCCESS, EFAULT, l_exit);

	/* Second pass - actually encode to a known buffer */
	outbuf->buf = malloc(required_size);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO(outbuf->buf != NULL, ENOMEM, l_exit);

	output.ptr = outbuf->buf;
	output.len = required_size;
	QCBOREncode_Init(&ctx, output);
	encode_device_object_locked(&ctx, device, context->slot_idx);

	err = QCBOREncode_Finish(&ctx, &encoded);

	if (err != QCBOR_SUCCESS) {
		free(outbuf->buf);
		rc = -EFAULT; // FIXME: Is this correct?
		goto l_exit;
	}

	outbuf->length = required_size;
	rc = 0;

l_exit:
	return rc;
}

static http_res_code_t find_nand_device_and_dispatch_cb(request_t *r,
    void *udata,
    errno_t (*on_find_cb)(const struct nand_device *device, void *udata))
{
	errno_t rc;
	rc = GLOBAL_PLATFORM_LOCATE_NAND_DEVICE(
	    &r->request_details.bus_id_locator, r->request_details.slot_idx,
	    udata, on_find_cb);
	return rc;
}

static http_res_code_t find_nand_device_and_dispatch_mutating_cb(request_t *r,
    void *udata, errno_t (*on_find_cb)(struct nand_device *device, void *udata))
{
	errno_t rc;
	rc = GLOBAL_PLATFORM_LOCATE_NAND_DEVICE_AS_MUTABLE(
	    &r->request_details.bus_id_locator, r->request_details.slot_idx,
	    udata, on_find_cb);
	return rc;
}

static errno_t query_device_cmd(request_t *r, char8_t **buf, size_t *buf_size,
    struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct query_device_cmd_context context;

	if (r->body.len != 0)
		return -EINVAL;

	context.slot_idx = r->request_details.slot_idx;
	rc =
	    find_nand_device_and_dispatch_cb(r, &context, query_device_on_find);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO_AND_MESSAGE(rc, errno_buf, l_exit);

	*buf_size = context.outbuf.length;
	*buf = context.outbuf.buf;
	return 0;
l_exit:
	return rc;
}

/* This header is used as base object (kind of OOP) for all context objects */
struct uuid_based_context_header {
	const struct imnand_request *details;
	struct errno_message_buf *errno_buf;
};

struct uuid_based_with_input_no_output_cmd_context {
	struct uuid_based_context_header hdr;
	/* The input is inside the body request */
	const struct request_body *body;
	errno_t (*on_find_after_uuid_matches)(struct nand_device *device,
	    struct uuid_based_with_input_no_output_cmd_context *context);
};

static inline void init_uuid_based_with_input_no_output_cmd_context(
    struct uuid_based_with_input_no_output_cmd_context *context,
    const struct imnand_request *details, struct errno_message_buf *errno_buf,
    const struct request_body *body,
    errno_t (*on_find_after_uuid_matches)(struct nand_device *device,
	struct uuid_based_with_input_no_output_cmd_context *context))
{
	context->hdr.details = details;
	context->hdr.errno_buf = errno_buf;
	context->body = body;
	context->on_find_after_uuid_matches = on_find_after_uuid_matches;
}

struct uuid_based_no_input_no_output_cmd_context {
	/* When there is no input body, the parameters simply come from the URI
	 */
	struct uuid_based_context_header hdr;
	errno_t (*on_find_after_uuid_matches)(struct nand_device *device,
	    struct uuid_based_no_input_no_output_cmd_context *context);
};

static inline void init_uuid_based_no_input_no_output_cmd_context(
    struct uuid_based_no_input_no_output_cmd_context *context,
    const struct imnand_request *details, struct errno_message_buf *errno_buf,
    errno_t (*on_find_after_uuid_matches)(struct nand_device *device,
	struct uuid_based_no_input_no_output_cmd_context *context))
{
	context->hdr.details = details;
	context->hdr.errno_buf = errno_buf;
	context->on_find_after_uuid_matches = on_find_after_uuid_matches;
}

struct readonly_no_input_with_output_cmd_context {
	struct uuid_based_context_header hdr;

	/* The command allocates this buffer and return it to the handler
	 * upon success.
	 */
	char8_t **outbuf;
	size_t *outbuf_size;

	errno_t (*on_find_after_uuid_matches)(const struct nand_device *device,
	    struct readonly_no_input_with_output_cmd_context *context);
};

static inline void init_readonly_uuid_based_no_input_with_output_cmd_context(
    struct readonly_no_input_with_output_cmd_context *context,
    const struct imnand_request *details, struct errno_message_buf *errno_buf,
    char8_t **outbuf, size_t *outbuf_size,
    errno_t (*on_find_after_uuid_matches)(const struct nand_device *device,
	struct readonly_no_input_with_output_cmd_context *context))
{
	context->hdr.details = details;
	context->hdr.errno_buf = errno_buf;
	context->outbuf = outbuf;
	context->outbuf_size = outbuf_size;
	context->on_find_after_uuid_matches = on_find_after_uuid_matches;
}

struct uuid_based_with_input_with_output_cmd_context {
	struct uuid_based_context_header hdr;
	/* The input is inside the body request */
	const struct request_body *body;

	/* The command allocates this buffer and return it to the handler
	 * upon success.
	 */
	char8_t **outbuf;
	size_t *outbuf_size;

	errno_t (*on_find_after_uuid_matches)(struct nand_device *device,
	    struct uuid_based_with_input_with_output_cmd_context *context);
};

static inline void init_uuid_based_with_input_with_output_cmd_context(
    struct uuid_based_with_input_with_output_cmd_context *context,
    const struct imnand_request *details, struct errno_message_buf *errno_buf,
    const struct request_body *body, char8_t **outbuf, size_t *outbuf_size,
    errno_t (*on_find_after_uuid_matches)(struct nand_device *device,
	struct uuid_based_with_input_with_output_cmd_context *context))
{
	context->hdr.details = details;
	context->hdr.errno_buf = errno_buf;
	context->body = body;
	context->outbuf = outbuf;
	context->outbuf_size = outbuf_size;
	context->on_find_after_uuid_matches = on_find_after_uuid_matches;
}

static errno_t check_matching_uuid_in_header(
    const struct nand_device *device, void *udata)
{
	struct uuid_based_context_header *context_hdr = udata;
	if (!uuid_v4_equals(&context_hdr->details->dev_uuid, &device->uuid))
		return -ENXIO;
	return 0;
}

static errno_t on_find_dispatch_no_input_no_output_cb(
    struct nand_device *device, void *udata)
{
	errno_t rc;
	struct uuid_based_no_input_no_output_cmd_context *context;
	rc = check_matching_uuid_in_header(device, udata);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);
	context = udata;
	return context->on_find_after_uuid_matches(device, udata);
}

static errno_t on_find_dispatch_with_input_no_output_cb(
    struct nand_device *device, void *udata)
{
	errno_t rc;
	struct uuid_based_with_input_no_output_cmd_context *context;
	rc = check_matching_uuid_in_header(device, udata);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);
	context = udata;
	return context->on_find_after_uuid_matches(device, udata);
}

static errno_t on_find_dispatch_no_input_with_output_cb(
    const struct nand_device *device, void *udata)
{
	errno_t rc;
	struct readonly_no_input_with_output_cmd_context *context;
	rc = check_matching_uuid_in_header(device, udata);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);
	context = udata;
	return context->on_find_after_uuid_matches(device, udata);
}

static errno_t on_find_dispatch_with_input_with_output_cb(
    struct nand_device *device, void *udata)
{
	errno_t rc;
	struct uuid_based_with_input_with_output_cmd_context *context;
	rc = check_matching_uuid_in_header(device, udata);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);
	context = udata;
	return context->on_find_after_uuid_matches(device, udata);
}

static errno_t load_mtd_on_find(struct nand_device *device,
    struct uuid_based_with_input_with_output_cmd_context *context)
{
	errno_t rc;
	uint8_t *outbuf;
	uuid_v4_string_view_t uuid_stringview;
	uuid_v4_t new_cookie;
	cfg_return_code_t cfg_ret;
	byte_buffer_t body_buffer;
	uint8_t cbor_buffer[1024];
	UsefulBuf storage = {cbor_buffer, sizeof(cbor_buffer)};
	QCBOREncodeContext ctx;
	UsefulBufC cookie_text;
	UsefulBufC encoded;
	QCBORError err;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    !device->conf.owned, context->hdr.errno_buf, EPERM, l_exit);

	/* Generate UUIDv4 for cookie and copy its string to the output buffer
	 */
	rc = uuid_generate_new_v4(&new_cookie);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO(rc, l_exit);

	uuid_v4_to_string_view(&new_cookie, &uuid_stringview);

	QCBOREncode_Init(&ctx, storage);
	QCBOREncode_OpenMap(&ctx);

	cookie_text.ptr = uuid_stringview.chars;
	cookie_text.len = UUID_V4_STRING_LEN_WITHOUT_NULL_TERMINATION;
	QCBOREncode_AddTextToMapSZ(&ctx, "cookie", cookie_text);

	QCBOREncode_CloseMap(&ctx);

	err = QCBOREncode_Finish(&ctx, &encoded);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    err == QCBOR_SUCCESS, context->hdr.errno_buf, EIO, l_exit)

	outbuf = malloc(encoded.len);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    outbuf != NULL, context->hdr.errno_buf, ENOMEM, l_exit);

	memcpy(&device->conf.cookie, &new_cookie, sizeof(new_cookie));

	body_buffer.buf =
	    CHAR_BUFFER_AS_BYTE_BUFFER_POINTER(context->body->buf);
	body_buffer.length = context->body->len;

	// FIXME: Try to get a more detailed message from the JSON parser.
	cfg_ret =
	    proxy_cfg_parse_config_buffer(&body_buffer, &device->conf.scheme);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    !CFG_RC_CHECK_FAILURE(cfg_ret), context->hdr.errno_buf, EINVAL,
	    free_buf);

	rc = nand_device_create_proxy_queues_locked(device);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO_AND_MESSAGE(
	    rc, context->hdr.errno_buf, destroy_configuration_scheme);

	memcpy(outbuf, cbor_buffer, encoded.len);
	*context->outbuf = (uint8_t *)outbuf;
	*context->outbuf_size = encoded.len;
	device->conf.owned = true;
	return 0;

destroy_configuration_scheme:
	destroy_cfg_scheme(&device->conf.scheme);
free_buf:
	free(outbuf);
l_exit:
	return rc;
}

static errno_t load_mtd_cmd(request_t *r, char8_t **outbuf, size_t *outbuf_size,
    struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct uuid_based_with_input_with_output_cmd_context context;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len != 0, errno_buf, EINVAL, l_exit);

	init_uuid_based_with_input_with_output_cmd_context(&context,
	    &r->request_details, errno_buf, &r->body, outbuf, outbuf_size,
	    load_mtd_on_find);
	return find_nand_device_and_dispatch_mutating_cb(
	    r, &context, on_find_dispatch_with_input_with_output_cb);
l_exit:
	return rc;
}

static errno_t unload_mtd_on_find(struct nand_device *device,
    struct uuid_based_no_input_no_output_cmd_context *context)
{
	errno_t rc;
	UNUSED(context);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    device->conf.owned, context->hdr.errno_buf, EINVAL, l_exit);
	nand_device_unload_proxy_configuration_locked(device);
	return 0;
l_exit:
	return rc;
}

static errno_t unload_mtd_cmd(request_t *r, char8_t **outbuf,
    size_t *outbuf_size, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct uuid_based_no_input_no_output_cmd_context context;
	ENDPOINT_HAS_NO_OUTPUT(outbuf, outbuf_size);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len == 0, errno_buf, EINVAL, l_exit);

	init_uuid_based_no_input_no_output_cmd_context(
	    &context, &r->request_details, errno_buf, unload_mtd_on_find);
	return find_nand_device_and_dispatch_mutating_cb(
	    r, &context, on_find_dispatch_no_input_no_output_cb);
l_exit:
	return rc;
}

static errno_t reload_mtd_on_find(struct nand_device *device,
    struct uuid_based_with_input_with_output_cmd_context *context)
{
	errno_t rc;
	struct uuid_based_no_input_no_output_cmd_context unload_context;

	/* We set the callback to unload_mtd_on_find, although it's never
	 * get called in this flow.
	 */
	init_uuid_based_no_input_no_output_cmd_context(&unload_context,
	    context->hdr.details, context->hdr.errno_buf, unload_mtd_on_find);
	rc = unload_mtd_on_find(device, &unload_context);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	/* IMPORTANT NOTE: It's possible we might fail in this load call,
	 * which will leave the device unloaded.
	 *
	 * This is basically a non-issue, and reverting back is the
	 * responsibility of the user client.
	 */
	return load_mtd_on_find(device, context);
}

static errno_t reload_mtd_cmd(request_t *r, char8_t **outbuf,
    size_t *outbuf_size, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct uuid_based_with_input_with_output_cmd_context context;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len != 0, errno_buf, EINVAL, l_exit);

	init_uuid_based_with_input_with_output_cmd_context(&context,
	    &r->request_details, errno_buf, &r->body, outbuf, outbuf_size,
	    reload_mtd_on_find);
	return find_nand_device_and_dispatch_mutating_cb(
	    r, &context, on_find_dispatch_with_input_with_output_cb);
l_exit:
	return rc;
}

/* The cookie only ensures that the client has the authority to erase the device,
 * because loading a configuration makes the client that did it the owner.
 *
 * The configuration itself doesn't change the semantics of erasing at all - the
 * same blocks are erased in the same way, no matter what it contains.
 */
static errno_t check_erase_authority(const struct nand_device *device,
    const struct uuid_based_context_header *hdr)
{
	errno_t rc;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    device->conf.owned, hdr->errno_buf, EINVAL, l_exit);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    uuid_v4_equals(&hdr->details->cookie, &device->conf.cookie),
	    hdr->errno_buf, EPERM, l_exit);

	return 0;
l_exit:
	return rc;
}

static errno_t erase_all_mtd_blocks_on_find(struct nand_device *device,
    struct uuid_based_no_input_no_output_cmd_context *context)
{
	errno_t rc;

	rc = check_erase_authority(device, &context->hdr);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	GLOBAL_PLATFRM_IO_DISPATCH(
	    rc, erase_all_blocks, device, context->hdr.errno_buf);
	return rc;
}

static errno_t erase_device_all_blocks_cmd(request_t *r, char8_t **outbuf,
    size_t *outbuf_size, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct uuid_based_no_input_no_output_cmd_context context;
	ENDPOINT_HAS_NO_OUTPUT(outbuf, outbuf_size);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len == 0, errno_buf, EINVAL, l_exit);

	init_uuid_based_no_input_no_output_cmd_context(&context,
	    &r->request_details, errno_buf, erase_all_mtd_blocks_on_find);
	return find_nand_device_and_dispatch_mutating_cb(
	    r, &context, on_find_dispatch_no_input_no_output_cb);
l_exit:
	return rc;
}

static errno_t erase_mtd_block_on_find(struct nand_device *device,
    struct uuid_based_no_input_no_output_cmd_context *context)
{
	errno_t rc;
	idx_t block = context->hdr.details->index;

	rc = check_erase_authority(device, &context->hdr);
	CHECK_RC_NON_NEGATIVE_OR_RETURN_RC(rc);

	GLOBAL_PLATFRM_IO_DISPATCH(
	    rc, erase_block, device, block, context->hdr.errno_buf);
	return rc;
}

static errno_t erase_device_block_cmd(request_t *r, char8_t **outbuf,
    size_t *outbuf_size, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct uuid_based_no_input_no_output_cmd_context context;
	ENDPOINT_HAS_NO_OUTPUT(outbuf, outbuf_size);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len == 0, errno_buf, EINVAL, l_exit);

	init_uuid_based_no_input_no_output_cmd_context(
	    &context, &r->request_details, errno_buf, erase_mtd_block_on_find);
	return find_nand_device_and_dispatch_mutating_cb(
	    r, &context, on_find_dispatch_no_input_no_output_cb);
l_exit:
	return rc;
}

static errno_t write_page_to_mtd_on_find(struct nand_device *device,
    struct uuid_based_with_input_no_output_cmd_context *context)
{
	errno_t rc;
	idx_t page;
	uint8_t *buf;
	size_t len;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    device->conf.owned, context->hdr.errno_buf, EINVAL, l_exit);

	page = context->hdr.details->index;
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    page < device->total_pages_count, context->hdr.errno_buf, EINVAL,
	    l_exit);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    uuid_v4_equals(&context->hdr.details->cookie, &device->conf.cookie),
	    context->hdr.errno_buf, EPERM, l_exit);

	buf = (uint8_t *)context->body->buf;
	len = context->body->len;
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    len == device->geometry.page_data_size, context->hdr.errno_buf,
	    EINVAL, l_exit);

	GLOBAL_PLATFRM_IO_DISPATCH(
	    rc, write_page, device, page, buf, len, context->hdr.errno_buf);
l_exit:
	return rc;
}

static errno_t write_device_page_cmd(request_t *r, char8_t **outbuf,
    size_t *outbuf_size, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct uuid_based_with_input_no_output_cmd_context context;
	ENDPOINT_HAS_NO_OUTPUT(outbuf, outbuf_size);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len != 0, errno_buf, EINVAL, l_exit);

	init_uuid_based_with_input_no_output_cmd_context(&context,
	    &r->request_details, errno_buf, &r->body,
	    write_page_to_mtd_on_find);
	return find_nand_device_and_dispatch_mutating_cb(
	    r, &context, on_find_dispatch_with_input_no_output_cb);
l_exit:
	return rc;
}

static errno_t read_page_from_mtd_on_find(const struct nand_device *device,
    struct readonly_no_input_with_output_cmd_context *context)
{
	errno_t rc;
	idx_t page;
	size_t len;
	uint8_t *buf;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    device->conf.owned, context->hdr.errno_buf, EIO, l_exit);

	page = context->hdr.details->index;
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    page < device->total_pages_count, context->hdr.errno_buf, EINVAL,
	    l_exit);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    uuid_v4_equals(&context->hdr.details->cookie, &device->conf.cookie),
	    context->hdr.errno_buf, EPERM, l_exit);

	/* We read a whole page - however, we don't read the OOB bytes
	 * as the whole idea behind ufedm is to handle them transparently
	 * for the user so the output data is usable and continuous.
	 */
	len = device->geometry.page_data_size;
	buf = malloc(len);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    buf != NULL, context->hdr.errno_buf, ENOMEM, l_exit);

	GLOBAL_PLATFRM_IO_DISPATCH(
	    rc, read_page, device, page, buf, len, context->hdr.errno_buf);
	CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO_AND_MESSAGE(
	    rc, context->hdr.errno_buf, free_buf);

	*context->outbuf = buf;
	*context->outbuf_size = len;
	return 0;

free_buf:
	free(buf);
l_exit:
	return rc;
}

static errno_t read_device_page_cmd(request_t *r, char8_t **outbuf,
    size_t *outbuf_size, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct readonly_no_input_with_output_cmd_context context;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len == 0, errno_buf, EINVAL, l_exit);

	init_readonly_uuid_based_no_input_with_output_cmd_context(&context,
	    &r->request_details, errno_buf, outbuf, outbuf_size,
	    read_page_from_mtd_on_find);
	/* The read command is specifically not considered mutating
	 * so we don't mark it as such. It should give a possibility
	 * to read multiple pages at once.
	 */
	return find_nand_device_and_dispatch_cb(
	    r, &context, on_find_dispatch_no_input_with_output_cb);
l_exit:
	return rc;
}

static errno_t write_block_to_mtd_on_find(struct nand_device *device,
    struct uuid_based_with_input_no_output_cmd_context *context)
{
	errno_t rc;
	idx_t block;
	uint8_t *buf, *cur;
	size_t len;
	size_t page_index, last_page_index;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    device->conf.owned, context->hdr.errno_buf, EINVAL, l_exit);

	block = context->hdr.details->index;
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    block < device->geometry.blocks_cnt, context->hdr.errno_buf, EINVAL,
	    l_exit);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    uuid_v4_equals(&context->hdr.details->cookie, &device->conf.cookie),
	    context->hdr.errno_buf, EPERM, l_exit);

	buf = (uint8_t *)context->body->buf;
	len = context->body->len;
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    len == device->eraseblock_data_size, context->hdr.errno_buf, EINVAL,
	    l_exit);

	page_index = device->geometry.pages_per_block * block;
	last_page_index = device->geometry.pages_per_block * (block + 1);
	cur = buf;
	for (; page_index < last_page_index; page_index++) {
		GLOBAL_PLATFRM_IO_DISPATCH(rc, write_page, device, page_index,
		    cur, device->geometry.page_data_size,
		    context->hdr.errno_buf);
		CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO_AND_MESSAGE(
		    rc, context->hdr.errno_buf, l_exit);
		cur += device->geometry.page_data_size;
	}

	return 0;
l_exit:
	return rc;
}

static errno_t write_device_block_cmd(request_t *r, char8_t **outbuf,
    size_t *outbuf_size, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct uuid_based_with_input_no_output_cmd_context context;
	ENDPOINT_HAS_NO_OUTPUT(outbuf, outbuf_size);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len != 0, errno_buf, EINVAL, l_exit);

	init_uuid_based_with_input_no_output_cmd_context(&context,
	    &r->request_details, errno_buf, &r->body,
	    write_block_to_mtd_on_find);
	return find_nand_device_and_dispatch_mutating_cb(
	    r, &context, on_find_dispatch_with_input_no_output_cb);
l_exit:
	return rc;
}

static errno_t read_block_from_mtd_on_find(const struct nand_device *device,
    struct readonly_no_input_with_output_cmd_context *context)
{
	errno_t rc;
	idx_t block;
	size_t len;
	uint8_t *buf, *cur;
	size_t page_index, last_page_index;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    device->conf.owned, context->hdr.errno_buf, EIO, l_exit);

	block = context->hdr.details->index;
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    block < device->geometry.blocks_cnt, context->hdr.errno_buf, EINVAL,
	    l_exit);

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    uuid_v4_equals(&context->hdr.details->cookie, &device->conf.cookie),
	    context->hdr.errno_buf, EPERM, l_exit);

	/* We read a whole block - however, we don't read the OOB bytes
	 * as the whole idea behind ufedm is to handle them transparently
	 * for the user so the output data is usable and continuous.
	 */
	len =
	    device->geometry.page_data_size * device->geometry.pages_per_block;
	buf = malloc(len);
	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    buf != NULL, context->hdr.errno_buf, ENOMEM, l_exit);

	cur = buf;
	page_index = device->geometry.pages_per_block * block;
	last_page_index = device->geometry.pages_per_block * (block + 1);
	for (; page_index < last_page_index; page_index++) {
		GLOBAL_PLATFRM_IO_DISPATCH(rc, read_page, device, page_index,
		    cur, device->geometry.page_data_size,
		    context->hdr.errno_buf);
		CHECK_RC_NON_NEGATIVE_OR_THROW_ERRNO_AND_MESSAGE(
		    rc, context->hdr.errno_buf, free_buf);
		cur += device->geometry.page_data_size;
	}

	*context->outbuf = buf;
	*context->outbuf_size = len;
	return 0;

free_buf:
	free(buf);
l_exit:
	return rc;
}

static errno_t read_device_block_cmd(request_t *r, char8_t **outbuf,
    size_t *outbuf_size, struct errno_message_buf *errno_buf)
{
	errno_t rc;
	struct readonly_no_input_with_output_cmd_context context;

	CHECK_CONDITION_OR_EXIT_WITH_ERRNO_AND_MESSAGE(
	    r->body.len == 0, errno_buf, EINVAL, l_exit);

	init_readonly_uuid_based_no_input_with_output_cmd_context(&context,
	    &r->request_details, errno_buf, outbuf, outbuf_size,
	    read_block_from_mtd_on_find);
	/* The read command is specifically not considered mutating
	 * so we don't mark it as such. It should give a possibility
	 * to read multiple pages at once.
	 */
	return find_nand_device_and_dispatch_cb(
	    r, &context, on_find_dispatch_no_input_with_output_cb);
l_exit:
	return rc;
}

#define PARSER_KEY_MATCH(__key, __name) (strcmp(__key, __name) == 0)

#define TRY_MATCH_CMD_KEY(__cmdp, __key_value, __name, __key)                  \
	do {                                                                   \
		if (PARSER_KEY_MATCH(__key, __name)) {                         \
			*__cmdp = __key_value;                                 \
			return true;                                           \
		}                                                              \
	} while (0)

static bool parse_cmd_in_path(const char *path, enum imnand_protocol_cmd *cmdp)
{
	TRY_MATCH_CMD_KEY(cmdp, IMNAND_PROTOCOL_CMD_PING, "ping", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_QUERY_PLATFORM, "query_platform", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_QUERY_DEVICES, "query_devices", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_QUERY_DEVICE, "query_device", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_LOAD_MTD_CONFIGURATION, "load_mtd", path);
	TRY_MATCH_CMD_KEY(cmdp, IMNAND_PROTOCOL_CMD_UNLOAD_MTD_CONFIGURATION,
	    "unload_mtd", path);
	TRY_MATCH_CMD_KEY(cmdp, IMNAND_PROTOCOL_CMD_RELOAD_MTD_CONFIGURATION,
	    "reload_mtd", path);
	TRY_MATCH_CMD_KEY(cmdp, IMNAND_PROTOCOL_CMD_ERASE_DEVICE_ALL_BLOCKS,
	    "erase_all_blocks", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_ERASE_DEVICE_BLOCK, "erase_block", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_WRITE_DEVICE_PAGE, "write_page", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_READ_DEVICE_PAGE, "read_page", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_READ_DEVICE_BLOCK, "read_block", path);
	TRY_MATCH_CMD_KEY(
	    cmdp, IMNAND_PROTOCOL_CMD_WRITE_DEVICE_BLOCK, "write_block", path);
	return false;
}

struct cmd_parser {
	cmd_parse_func_t parse;
	/* Only relevant on sucess - on error, a CBOR encoded message is sent */
	http_output_content_type_t output_content_type;
	cmd_work_func_t cmd;
};

static struct cmd_parser cmds[__IMNAND_PROTOCOL_LAST_INDEX] = {
    /* IMNAND_PROTOCOL_CMD_PING */
    {.parse = NULL,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_PLAIN_TEXT,
	.cmd = ping_cmd},
    /* IMNAND_PROTOCOL_CMD_QUERY_PLATFORM */
    {.parse = NULL,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_PLAIN_TEXT,
	.cmd = query_platform_cmd},
    /* IMNAND_PROTOCOL_CMD_QUERY_DEVICES */
    {.parse = NULL,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_CBOR,
	.cmd = query_devices_cmd},

    /* IMNAND_PROTOCOL_CMD_QUERY_DEVICE */
    {.parse = imnand_protocol_cmd_with_bus_locator_and_slot_id,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_CBOR,
	.cmd = query_device_cmd},
    /* IMNAND_PROTOCOL_CMD_LOAD_MTD_CONFIGURATION */
    {.parse = imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_CBOR,
	.cmd = load_mtd_cmd},
    /* IMNAND_PROTOCOL_CMD_UNLOAD_MTD_CONFIGURATION */
    {.parse = imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_EMPTY,
	.cmd = unload_mtd_cmd},
    /* IMNAND_PROTOCOL_CMD_RELOAD_MTD_CONFIGURATION */
    {.parse = imnand_protocol_cmd_with_bus_locator_and_slot_id_and_uuid,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_CBOR,
	.cmd = reload_mtd_cmd},

    /* IMNAND_PROTOCOL_CMD_ERASE_DEVICE_ALL_BLOCKS */
    {.parse = imnand_protocol_cmd_authenticated_with_bus_locator_and_slot_id,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_EMPTY,
	.cmd = erase_device_all_blocks_cmd},
    /* IMNAND_PROTOCOL_CMD_ERASE_DEVICE_BLOCK */
    {.parse =
	    imnand_protocol_cmd_authenticated_with_bus_locator_and_slot_id_and_item_id,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_EMPTY,
	.cmd = erase_device_block_cmd},

    /* IMNAND_PROTOCOL_CMD_WRITE_DEVICE_PAGE */
    {.parse =
	    imnand_protocol_cmd_authenticated_with_bus_locator_and_slot_id_and_item_id,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_EMPTY,
	.cmd = write_device_page_cmd},

    /* IMNAND_PROTOCOL_CMD_READ_DEVICE_PAGE */
    {.parse =
	    imnand_protocol_cmd_authenticated_with_bus_locator_and_slot_id_and_item_id,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_RAW_DATA,
	.cmd = read_device_page_cmd},

    /* IMNAND_PROTOCOL_CMD_WRITE_DEVICE_BLOCK */
    {.parse =
	    imnand_protocol_cmd_authenticated_with_bus_locator_and_slot_id_and_item_id,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_EMPTY,
	.cmd = write_device_block_cmd},

    /* IMNAND_PROTOCOL_CMD_READ_DEVICE_BLOCK */
    {.parse =
	    imnand_protocol_cmd_authenticated_with_bus_locator_and_slot_id_and_item_id,
	.output_content_type = HTTP_OUTPUT_CONTENT_TYPE_RAW_DATA,
	.cmd = read_device_block_cmd},
};

static http_res_code_t parse_path(request_t *r)
{
	int parser_rc;
	char *saveptr = NULL;
	size_t parameter_idx;
	cmd_parse_func_t cmd_parse;

	char *token = strtok_r(r->path, "/", &saveptr);

	if (!token) {
		return HTTP2_RES_CODE_FORBIDDEN;
	}

	if (!parse_cmd_in_path(token, &r->request_details.cmd)) {
		return HTTP2_RES_CODE_FORBIDDEN;
	}

	cmd_parse = cmds[(unsigned)r->request_details.cmd].parse;

	/* Get to the first parameter */
	token = strtok_r(NULL, "/", &saveptr);
	parameter_idx = 0;
	while (token != NULL) {
		if (!cmd_parse) {
			return HTTP2_RES_CODE_BAD_REQUEST;
		}
		parser_rc =
		    cmd_parse(&r->request_details, parameter_idx, token);
		/* Some error occured, give up */
		if (parser_rc < 0) {
			return HTTP2_RES_CODE_BAD_REQUEST;
		}
		token = strtok_r(NULL, "/", &saveptr);
		/* This is the last parameter to parse, so if there are more,
		 * fail now */
		if (parser_rc == 0) {
			if (!token)
				return HTTP2_RES_CODE_OK;

			return HTTP2_RES_CODE_BAD_REQUEST;
		}

		/* Otherwise, a positive value indicates remaining parameters to
		 * parse */
		parameter_idx++;
	}

	/* If there's no parse method, there is no need to parse anything */
	return cmd_parse ? HTTP2_RES_CODE_BAD_REQUEST : HTTP2_RES_CODE_OK;
}

static inline http_res_code_t errno_to_http_res_code(errno_t rc)
{
	if (rc < 0) {
		/* ENOENT is relatively close to 404 Not Found, and ENXIO is a
		 * signal of a gone resource to the client, hence that is
		 * represented by 410 Gone error code. 416 Range Not Satisfiable
		 * is the closest match to ERANGE I found. Everything else might
		 * be treated as internal server error (especially failed memory
		 * allocation, etc). In any other case, a better error code
		 * should be assigned and returned.
		 */
		if (rc == -ENOENT)
			return HTTP2_RES_CODE_NOT_FOUND;
		else if (rc == -ERANGE)
			return HTTP2_RES_CODE_RANGE_NOT_SATISFIABLE;
		else if (rc == -ENXIO)
			return HTTP2_RES_CODE_GONE;
		else if (rc == -ENOSYS)
			return HTTP2_RES_CODE_NOT_IMPLEMENTED;
		return HTTP2_RES_CODE_INTERNAL_ERROR;
	}
	return HTTP2_RES_CODE_OK;
}

static const char internal_error_str[] = "Internal Error\n";
static const char oom_error_str[] = "Out of memory\n";

static void decline_job_with_cbor_error_response(job_t *job,
    http_res_code_t res_code, errno_t rc, struct errno_message_buf *errno_buf)
{
	char8_t *outbuf;
	uint8_t buffer[1024];
	UsefulBuf storage = {buffer, sizeof(buffer)};
	QCBOREncodeContext ctx;
	UsefulBufC reason_text;
	UsefulBufC encoded;
	QCBORError err;
	VERIFY(res_code != HTTP2_RES_CODE_OK);

	QCBOREncode_Init(&ctx, storage);
	QCBOREncode_OpenMap(&ctx);

	reason_text.ptr = errno_buf->chars;
	reason_text.len = strlen(errno_buf->chars);
	QCBOREncode_AddInt64ToMapSZ(&ctx, "positive_errno", -rc);
	QCBOREncode_AddTextToMapSZ(&ctx, "reason", reason_text);

	QCBOREncode_CloseMap(&ctx);

	err = QCBOREncode_Finish(&ctx, &encoded);

	if (err != QCBOR_SUCCESS) {
		/* We can't even create a CBOR output, so use plain text only */
		outbuf = (char8_t *)strdup(internal_error_str);
		mark_job_completed(job, outbuf,
		    outbuf ? STRING_VIEW_LENGTH_FROM_CHAR_BUFFER(
				 internal_error_str)
			   : 0,
		    HTTP2_RES_CODE_INTERNAL_ERROR,
		    HTTP_OUTPUT_CONTENT_TYPE_PLAIN_TEXT);
		return;
	}

	outbuf = (char8_t *)malloc(encoded.len);
	if (!outbuf) {
		/* We can't even create a CBOR output, so use plain text only */
		outbuf = (char8_t *)strdup(oom_error_str);
		mark_job_completed(job, outbuf,
		    outbuf ? STRING_VIEW_LENGTH_FROM_CHAR_BUFFER(oom_error_str)
			   : 0,
		    HTTP2_RES_CODE_INTERNAL_ERROR,
		    HTTP_OUTPUT_CONTENT_TYPE_PLAIN_TEXT);
		return;
	}

	memcpy(outbuf, encoded.ptr, encoded.len);
	mark_job_completed(
	    job, outbuf, encoded.len, res_code, HTTP_OUTPUT_CONTENT_TYPE_CBOR);
}

/*
 * Runs in a worker thread.
 * Never access nghttp2_session here.
 */
void do_endpoint_work(uv_work_t *work)
{
	errno_t rc;
	char8_t *out_buffer;
	size_t outbuf_size;
	struct cmd_parser *parser;
	job_t *job = (job_t *)work->data;
	request_t *r = job->request;
	http_res_code_t http_res_code;
	cmd_work_func_t cmd_func;
	struct errno_message_buf errno_buf;

	http_res_code = parse_path(r);
	if (http_res_code != HTTP2_RES_CODE_OK) {
		snprintf(errno_buf.chars, sizeof(errno_buf.chars),
		    "requested path rejected by parser");
		decline_job_with_cbor_error_response(
		    job, http_res_code, EINVAL, &errno_buf);
		return;
	}

	parser = &cmds[(unsigned)r->request_details.cmd];
	cmd_func = parser->cmd;
	memset(&errno_buf, 0, sizeof(errno_buf));
	rc = cmd_func(r, &out_buffer, &outbuf_size, &errno_buf);
	if (rc < 0) {
		http_res_code = errno_to_http_res_code(rc);
		decline_job_with_cbor_error_response(
		    job, http_res_code, rc, &errno_buf);
		return;
	}

	if (parser->output_content_type == HTTP_OUTPUT_CONTENT_TYPE_EMPTY) {
		out_buffer = NULL;
		outbuf_size = 0;
	} else {
		VERIFY(out_buffer != NULL);
		VERIFY(outbuf_size != 0);
	}

	mark_job_completed(job, out_buffer, outbuf_size, HTTP2_RES_CODE_OK,
	    parser->output_content_type);
}
