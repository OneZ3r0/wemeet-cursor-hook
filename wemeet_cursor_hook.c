#define _GNU_SOURCE

#include <dbus/dbus.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PORTAL_BUS_NAME "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define SCREENCAST_IFACE "org.freedesktop.portal.ScreenCast"
#define SELECT_SOURCES "SelectSources"
#define CURSOR_EMBEDDED 2u

static int debug_enabled = 0;

static void *
must_dlsym(const char *symbol)
{
    dlerror();

    void *ptr = dlsym(RTLD_NEXT, symbol);
    const char *err = dlerror();

    if (err != NULL || ptr == NULL) {
        fprintf(stderr,
                "[wemeet-cursor-hook] failed to resolve %s: %s\n",
                symbol,
                err != NULL ? err : "unknown error");
        abort();
    }

    return ptr;
}

static void
debug_method_call(DBusMessage *message)
{
    if (!debug_enabled || message == NULL) {
        return;
    }

    if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_CALL) {
        return;
    }

    fprintf(stderr,
            "[wemeet-cursor-hook] dbus call: dest=%s path=%s iface=%s member=%s\n",
            dbus_message_get_destination(message) ?: "(null)",
            dbus_message_get_path(message) ?: "(null)",
            dbus_message_get_interface(message) ?: "(null)",
            dbus_message_get_member(message) ?: "(null)");
}

static int
is_target_select_sources(DBusMessage *message)
{
    if (message == NULL) {
        return 0;
    }

    if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_CALL) {
        return 0;
    }

    const char *member = dbus_message_get_member(message);
    if (member == NULL || strcmp(member, SELECT_SOURCES) != 0) {
        return 0;
    }

    const char *iface = dbus_message_get_interface(message);
    if (iface == NULL || strcmp(iface, SCREENCAST_IFACE) != 0) {
        return 0;
    }

    const char *path = dbus_message_get_path(message);
    if (path != NULL && strcmp(path, PORTAL_PATH) != 0) {
        return 0;
    }

    const char *dest = dbus_message_get_destination(message);
    if (dest != NULL && strcmp(dest, PORTAL_BUS_NAME) != 0) {
        return 0;
    }

    return 1;
}

static dbus_bool_t
append_basic_variant(DBusMessageIter *dict_array,
                     const char      *key,
                     int              type,
                     const void      *value)
{
    DBusMessageIter dict;
    DBusMessageIter variant;
    const char *signature = NULL;

    switch (type) {
    case DBUS_TYPE_UINT32:
        signature = "u";
        break;
    case DBUS_TYPE_BOOLEAN:
        signature = "b";
        break;
    case DBUS_TYPE_STRING:
        signature = "s";
        break;
    case DBUS_TYPE_OBJECT_PATH:
        signature = "o";
        break;
    default:
        return FALSE;
    }

    if (!dbus_message_iter_open_container(dict_array,
                                          DBUS_TYPE_DICT_ENTRY,
                                          NULL,
                                          &dict)) {
        return FALSE;
    }

    if (!dbus_message_iter_append_basic(&dict,
                                        DBUS_TYPE_STRING,
                                        &key)) {
        return FALSE;
    }

    if (!dbus_message_iter_open_container(&dict,
                                          DBUS_TYPE_VARIANT,
                                          signature,
                                          &variant)) {
        return FALSE;
    }

    if (!dbus_message_iter_append_basic(&variant, type, value)) {
        return FALSE;
    }

    if (!dbus_message_iter_close_container(&dict, &variant)) {
        return FALSE;
    }

    if (!dbus_message_iter_close_container(dict_array, &dict)) {
        return FALSE;
    }

    return TRUE;
}

static dbus_bool_t
copy_or_patch_option(DBusMessageIter *dict_array,
                     const char      *key,
                     DBusMessageIter *variant_in,
                     int             *saw_cursor_mode)
{
    DBusMessageIter child;
    dbus_message_iter_recurse(variant_in, &child);

    int type = dbus_message_iter_get_arg_type(&child);

    if (strcmp(key, "cursor_mode") == 0) {
        dbus_uint32_t old_mode = 0;
        dbus_uint32_t new_mode = CURSOR_EMBEDDED;

        if (type == DBUS_TYPE_UINT32) {
            dbus_message_iter_get_basic(&child, &old_mode);
        }

        *saw_cursor_mode = 1;

        fprintf(stderr,
                "[wemeet-cursor-hook] SelectSources: cursor_mode %u -> %u\n",
                old_mode,
                new_mode);

        return append_basic_variant(dict_array,
                                    key,
                                    DBUS_TYPE_UINT32,
                                    &new_mode);
    }

    switch (type) {
    case DBUS_TYPE_UINT32: {
        dbus_uint32_t value = 0;
        dbus_message_iter_get_basic(&child, &value);
        return append_basic_variant(dict_array,
                                    key,
                                    DBUS_TYPE_UINT32,
                                    &value);
    }

    case DBUS_TYPE_BOOLEAN: {
        dbus_bool_t value = FALSE;
        dbus_message_iter_get_basic(&child, &value);
        return append_basic_variant(dict_array,
                                    key,
                                    DBUS_TYPE_BOOLEAN,
                                    &value);
    }

    case DBUS_TYPE_STRING: {
        const char *value = NULL;
        dbus_message_iter_get_basic(&child, &value);
        return append_basic_variant(dict_array,
                                    key,
                                    DBUS_TYPE_STRING,
                                    &value);
    }

    case DBUS_TYPE_OBJECT_PATH: {
        const char *value = NULL;
        dbus_message_iter_get_basic(&child, &value);
        return append_basic_variant(dict_array,
                                    key,
                                    DBUS_TYPE_OBJECT_PATH,
                                    &value);
    }

    default:
        fprintf(stderr,
                "[wemeet-cursor-hook] unsupported option type: key=%s type=%c, skip patch\n",
                key,
                type);
        return FALSE;
    }
}

static DBusMessage *
patch_select_sources_message(DBusMessage *message)
{
    debug_method_call(message);

    if (!is_target_select_sources(message)) {
        return message;
    }

    DBusMessageIter in;

    if (!dbus_message_iter_init(message, &in)) {
        return message;
    }

    if (dbus_message_iter_get_arg_type(&in) != DBUS_TYPE_OBJECT_PATH) {
        fprintf(stderr,
                "[wemeet-cursor-hook] SelectSources: first arg is not object path\n");
        return message;
    }

    const char *session_handle = NULL;
    dbus_message_iter_get_basic(&in, &session_handle);

    if (!dbus_message_iter_next(&in)) {
        fprintf(stderr,
                "[wemeet-cursor-hook] SelectSources: missing options arg\n");
        return message;
    }

    if (dbus_message_iter_get_arg_type(&in) != DBUS_TYPE_ARRAY) {
        fprintf(stderr,
                "[wemeet-cursor-hook] SelectSources: second arg is not a{sv}\n");
        return message;
    }

    const char *destination = dbus_message_get_destination(message);
    const char *path = dbus_message_get_path(message);
    const char *iface = dbus_message_get_interface(message);
    const char *member = dbus_message_get_member(message);

    DBusMessage *patched =
        dbus_message_new_method_call(destination, path, iface, member);

    if (patched == NULL) {
        return message;
    }

    dbus_message_set_auto_start(patched,
                                dbus_message_get_auto_start(message));
    dbus_message_set_no_reply(patched,
                              dbus_message_get_no_reply(message));

    DBusMessageIter out;
    DBusMessageIter options_out;

    dbus_message_iter_init_append(patched, &out);

    if (!dbus_message_iter_append_basic(&out,
                                        DBUS_TYPE_OBJECT_PATH,
                                        &session_handle)) {
        dbus_message_unref(patched);
        return message;
    }

    if (!dbus_message_iter_open_container(&out,
                                          DBUS_TYPE_ARRAY,
                                          "{sv}",
                                          &options_out)) {
        dbus_message_unref(patched);
        return message;
    }

    DBusMessageIter options_in;
    dbus_message_iter_recurse(&in, &options_in);

    int saw_cursor_mode = 0;

    while (dbus_message_iter_get_arg_type(&options_in) != DBUS_TYPE_INVALID) {
        if (dbus_message_iter_get_arg_type(&options_in) != DBUS_TYPE_DICT_ENTRY) {
            dbus_message_unref(patched);
            return message;
        }

        DBusMessageIter dict_entry;
        dbus_message_iter_recurse(&options_in, &dict_entry);

        if (dbus_message_iter_get_arg_type(&dict_entry) != DBUS_TYPE_STRING) {
            dbus_message_unref(patched);
            return message;
        }

        const char *key = NULL;
        dbus_message_iter_get_basic(&dict_entry, &key);

        if (!dbus_message_iter_next(&dict_entry) ||
            dbus_message_iter_get_arg_type(&dict_entry) != DBUS_TYPE_VARIANT) {
            dbus_message_unref(patched);
            return message;
        }

        if (!copy_or_patch_option(&options_out,
                                  key,
                                  &dict_entry,
                                  &saw_cursor_mode)) {
            dbus_message_unref(patched);
            return message;
        }

        dbus_message_iter_next(&options_in);
    }

    if (!saw_cursor_mode) {
        dbus_uint32_t mode = CURSOR_EMBEDDED;

        fprintf(stderr,
                "[wemeet-cursor-hook] SelectSources: add cursor_mode = %u\n",
                mode);

        if (!append_basic_variant(&options_out,
                                  "cursor_mode",
                                  DBUS_TYPE_UINT32,
                                  &mode)) {
            dbus_message_unref(patched);
            return message;
        }
    }

    if (!dbus_message_iter_close_container(&out, &options_out)) {
        dbus_message_unref(patched);
        return message;
    }

    return patched;
}

static void
unref_if_patched(DBusMessage *patched, DBusMessage *original)
{
    if (patched != NULL && patched != original) {
        dbus_message_unref(patched);
    }
}

__attribute__((constructor))
static void
wemeet_cursor_hook_init(void)
{
    const char *debug = getenv("WEMEET_CURSOR_HOOK_DEBUG");

    if (debug != NULL && strcmp(debug, "0") != 0) {
        debug_enabled = 1;
    }

    fprintf(stderr,
            "[wemeet-cursor-hook] loaded libdbus hook, debug=%d\n",
            debug_enabled);
}

/* dbus_connection_send_with_reply */

typedef dbus_bool_t (*real_dbus_connection_send_with_reply_t)(
    DBusConnection  *connection,
    DBusMessage     *message,
    DBusPendingCall **pending_return,
    int              timeout_milliseconds
);

dbus_bool_t
dbus_connection_send_with_reply(DBusConnection  *connection,
                                DBusMessage     *message,
                                DBusPendingCall **pending_return,
                                int              timeout_milliseconds)
{
    static real_dbus_connection_send_with_reply_t real_func = NULL;

    if (real_func == NULL) {
        real_func = (real_dbus_connection_send_with_reply_t)
            must_dlsym("dbus_connection_send_with_reply");
    }

    DBusMessage *patched = patch_select_sources_message(message);

    dbus_bool_t ret = real_func(connection,
                                patched,
                                pending_return,
                                timeout_milliseconds);

    unref_if_patched(patched, message);

    return ret;
}

/* dbus_connection_send_with_reply_and_block */

typedef DBusMessage *(*real_dbus_connection_send_with_reply_and_block_t)(
    DBusConnection *connection,
    DBusMessage    *message,
    int             timeout_milliseconds,
    DBusError      *error
);

DBusMessage *
dbus_connection_send_with_reply_and_block(DBusConnection *connection,
                                          DBusMessage    *message,
                                          int             timeout_milliseconds,
                                          DBusError      *error)
{
    static real_dbus_connection_send_with_reply_and_block_t real_func = NULL;

    if (real_func == NULL) {
        real_func = (real_dbus_connection_send_with_reply_and_block_t)
            must_dlsym("dbus_connection_send_with_reply_and_block");
    }

    DBusMessage *patched = patch_select_sources_message(message);

    DBusMessage *ret = real_func(connection,
                                 patched,
                                 timeout_milliseconds,
                                 error);

    unref_if_patched(patched, message);

    return ret;
}

/* dbus_connection_send */

typedef dbus_bool_t (*real_dbus_connection_send_t)(
    DBusConnection *connection,
    DBusMessage    *message,
    dbus_uint32_t  *client_serial
);

dbus_bool_t
dbus_connection_send(DBusConnection *connection,
                     DBusMessage    *message,
                     dbus_uint32_t  *client_serial)
{
    static real_dbus_connection_send_t real_func = NULL;

    if (real_func == NULL) {
        real_func = (real_dbus_connection_send_t)
            must_dlsym("dbus_connection_send");
    }

    DBusMessage *patched = patch_select_sources_message(message);

    dbus_bool_t ret = real_func(connection,
                                patched,
                                client_serial);

    unref_if_patched(patched, message);

    return ret;
}

/* dbus_connection_send_preallocated */

typedef void (*real_dbus_connection_send_preallocated_t)(
    DBusConnection      *connection,
    DBusPreallocatedSend *preallocated,
    DBusMessage         *message,
    dbus_uint32_t       *client_serial
);

void
dbus_connection_send_preallocated(DBusConnection       *connection,
                                  DBusPreallocatedSend *preallocated,
                                  DBusMessage          *message,
                                  dbus_uint32_t        *client_serial)
{
    static real_dbus_connection_send_preallocated_t real_func = NULL;

    if (real_func == NULL) {
        real_func = (real_dbus_connection_send_preallocated_t)
            must_dlsym("dbus_connection_send_preallocated");
    }

    DBusMessage *patched = patch_select_sources_message(message);

    real_func(connection,
              preallocated,
              patched,
              client_serial);

    unref_if_patched(patched, message);
}
