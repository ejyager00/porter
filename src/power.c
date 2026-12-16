// SPDX-License-Identifier: GPL-3.0-or-later
#include "power.h"

/* logind's D-Bus API, shared by elogind and systemd-logind. */
#define LOGIND_NAME "org.freedesktop.login1"
#define LOGIND_PATH "/org/freedesktop/login1"
#define LOGIND_MANAGER "org.freedesktop.login1.Manager"

static const struct {
	const char *label;
	const char *icon;
	const char *method;
	const char *can_method;
	const char *failed;
} actions[PORTER_POWER_N_ACTIONS] = {
	[PORTER_POWER_SUSPEND] = { "Sleep", "porter-suspend-symbolic", "Suspend", "CanSuspend",
	                           "Couldn't sleep." },
	[PORTER_POWER_REBOOT] = { "Restart", "porter-reboot-symbolic", "Reboot", "CanReboot",
	                          "Couldn't restart." },
	[PORTER_POWER_POWEROFF] = { "Shut down", "porter-poweroff-symbolic", "PowerOff", "CanPowerOff",
	                            "Couldn't shut down." },
};

/* A Can* query (available set) or a power request (done set). */
typedef struct {
	PorterPowerAction action;
	PorterPowerAvailableFunc available;
	PorterPowerDoneFunc done;
	gpointer data;
	GCancellable *cancellable;
} Call;

static void
call_free(Call *call)
{
	g_clear_object(&call->cancellable);
	g_free(call);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(Call, call_free)

/* A private connection to the system bus, made asynchronously: a locker
 * started from "swayidle before-sleep" must never block on dbus-daemon
 * before it has the lock. Private, unlike g_bus_get()'s shared one, so it
 * doesn't raise SIGTERM when the bus goes away (exit-on-close) and can be
 * replaced once it's closed. */
static GDBusConnection *bus;
static gboolean connecting;
static GQueue waiting = G_QUEUE_INIT; /* Calls waiting for the connection */

const char *
porter_power_label(PorterPowerAction action)
{
	return actions[action].label;
}

const char *
porter_power_icon(PorterPowerAction action)
{
	return actions[action].icon;
}

const char *
porter_power_failed_message(PorterPowerAction action)
{
	return actions[action].failed;
}

static void on_can_reply(GObject *source, GAsyncResult *result, gpointer user_data);
static void on_request_reply(GObject *source, GAsyncResult *result, gpointer user_data);

/* Send @call over the ready connection; takes it over. */
static void
send_call(Call *call)
{
	if (call->available != NULL) {
		g_dbus_connection_call(bus, LOGIND_NAME, LOGIND_PATH, LOGIND_MANAGER,
		                       actions[call->action].can_method, NULL, G_VARIANT_TYPE("(s)"),
		                       G_DBUS_CALL_FLAGS_NONE, -1, call->cancellable, on_can_reply, call);
	} else {
		g_message("requesting %s", actions[call->action].method);
		g_dbus_connection_call(bus, LOGIND_NAME, LOGIND_PATH, LOGIND_MANAGER,
		                       actions[call->action].method, g_variant_new("(b)", FALSE), NULL,
		                       G_DBUS_CALL_FLAGS_NONE, -1, call->cancellable, on_request_reply, call);
	}
}

/* Finish @call without a connection; takes it over. */
static void
fail_call(Call *call, const GError *error)
{
	g_autoptr(Call) owned = call;
	if (g_cancellable_is_cancelled(call->cancellable))
		return;
	if (call->available != NULL)
		call->available(call->action, FALSE, call->data);
	else
		call->done(call->action, error, call->data);
}

static void
flush_waiting(const GError *error)
{
	Call *call;
	while ((call = g_queue_pop_head(&waiting)) != NULL) {
		if (bus != NULL && !g_cancellable_is_cancelled(call->cancellable))
			send_call(call);
		else
			fail_call(call, error);
	}
}

static void
on_connected(GObject *source, GAsyncResult *result, gpointer user_data)
{
	g_autoptr(GError) error = NULL;
	connecting = FALSE;
	bus = g_dbus_connection_new_for_address_finish(result, &error);
	if (bus == NULL)
		g_warning("system bus: %s", error->message);
	flush_waiting(error);
}

/* Send queued calls once the system bus is connected. */
static void
kick(void)
{
	if (connecting || g_queue_is_empty(&waiting))
		return;
	if (bus != NULL && g_dbus_connection_is_closed(bus)) {
		g_message("system bus connection closed; reconnecting");
		g_clear_object(&bus);
	}
	if (bus != NULL) {
		flush_waiting(NULL);
		return;
	}

	/* Only reads the environment; no I/O. */
	g_autoptr(GError) error = NULL;
	g_autofree char *address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM, NULL, &error);
	if (address == NULL) {
		g_warning("system bus: %s", error->message);
		flush_waiting(error);
		return;
	}
	connecting = TRUE;
	g_dbus_connection_new_for_address(address,
	                                  G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
	                                          G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
	                                  NULL, NULL, on_connected, NULL);
}

static Call *
call_new(PorterPowerAction action, GCancellable *cancellable, gpointer data)
{
	Call *call = g_new0(Call, 1);
	call->action = action;
	call->data = data;
	call->cancellable = cancellable != NULL ? g_object_ref(cancellable) : NULL;
	return call;
}

static void
on_can_reply(GObject *source, GAsyncResult *result, gpointer user_data)
{
	g_autoptr(Call) call = user_data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
	if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
		return;

	gboolean available = FALSE;
	if (reply != NULL) {
		const char *answer;
		g_variant_get(reply, "(&s)", &answer);
		/* "challenge" needs a polkit agent, which a greeter or locker
		 * doesn't have. */
		available = g_str_equal(answer, "yes");
		g_debug("logind %s: %s", actions[call->action].can_method, answer);
	} else {
		g_warning("logind %s: %s", actions[call->action].can_method, error->message);
	}
	call->available(call->action, available, call->data);
}

void
porter_power_query(GCancellable *cancellable, PorterPowerAvailableFunc func, gpointer data)
{
	for (int i = 0; i < PORTER_POWER_N_ACTIONS; i++) {
		Call *call = call_new(i, cancellable, data);
		call->available = func;
		g_queue_push_tail(&waiting, call);
	}
	kick();
}

static void
on_request_reply(GObject *source, GAsyncResult *result, gpointer user_data)
{
	g_autoptr(Call) call = user_data;
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
	if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
		return;
	if (error != NULL)
		g_warning("logind %s: %s", actions[call->action].method, error->message);
	call->done(call->action, error, call->data);
}

void
porter_power_request(PorterPowerAction action, GCancellable *cancellable,
                     PorterPowerDoneFunc done, gpointer data)
{
	Call *call = call_new(action, cancellable, data);
	call->done = done;
	g_queue_push_tail(&waiting, call);
	kick();
}
