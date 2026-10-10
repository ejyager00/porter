// SPDX-License-Identifier: GPL-3.0-or-later
#include "form.h"

struct _PorterForm {
	PorterMode mode;
	GPtrArray *sessions;   /* borrowed; dropdown positions index it in greet mode */
	const PorterSession *lock_session;
	char *time_format;
	char *date_format;

	GtkWidget *root;      /* owned: survives moves between monitor windows */
	GtkWidget *clock;
	GtkWidget *date;
	GtkWidget *user_entry;
	GtkWidget *password_entry;
	GtkWidget *session_dropdown;
	GtkWidget *error_label;
	GtkWidget *submit_button;
	GtkWidget *power_buttons[PORTER_POWER_N_ACTIONS];
	gboolean power_sensitive[PORTER_POWER_N_ACTIONS];

	gboolean busy;
	guint clock_source;

	PorterSubmitFunc submit;
	PorterPowerFunc power;
	gpointer handler_data;
};

static char *
format_now(const char *format, const char *fallback)
{
	g_autoptr(GDateTime) now = g_date_time_new_now_local();
	char *text = g_date_time_format(now, format);
	return text != NULL ? text : g_date_time_format(now, fallback);
}

static gboolean
update_clock(gpointer data)
{
	PorterForm *form = data;
	g_autofree char *time = format_now(form->time_format, "%H:%M");
	g_autofree char *date = format_now(form->date_format, "%x");
	gtk_label_set_text(GTK_LABEL(form->clock), time);
	gtk_label_set_text(GTK_LABEL(form->date), date);
	return G_SOURCE_CONTINUE;
}

/* The label always keeps its line, so the form doesn't shift when a message
 * appears. */
static void
set_message(PorterForm *form, const char *message)
{
	gtk_label_set_text(GTK_LABEL(form->error_label), message != NULL ? message : "");
	gtk_widget_set_opacity(form->error_label, message != NULL ? 1.0 : 0.0);
}

static void
update_sensitivity(PorterForm *form)
{
	gboolean greet = form->mode == PORTER_MODE_GREET;
	gboolean idle = !form->busy;

	gtk_widget_set_sensitive(form->user_entry, greet && idle);
	gtk_widget_set_sensitive(form->password_entry, idle);
	gtk_widget_set_sensitive(form->session_dropdown, greet && idle && form->sessions->len > 0);
	gtk_widget_set_sensitive(form->submit_button, idle);
	for (int i = 0; i < PORTER_POWER_N_ACTIONS; i++) {
		gboolean allowed = greet || i == PORTER_POWER_SUSPEND;
		gtk_widget_set_sensitive(form->power_buttons[i],
		                         idle && allowed && form->power_sensitive[i]);
	}
}

static const PorterSession *
selected_session(PorterForm *form)
{
	if (form->mode == PORTER_MODE_LOCK)
		return form->lock_session;
	guint index = gtk_drop_down_get_selected(GTK_DROP_DOWN(form->session_dropdown));
	if (index == GTK_INVALID_LIST_POSITION || index >= form->sessions->len)
		return NULL;
	return g_ptr_array_index(form->sessions, index);
}

static void
submit(PorterForm *form)
{
	if (form->busy || form->submit == NULL)
		return;

	g_autofree char *user = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(form->user_entry))));
	if (*user == '\0') {
		porter_form_fail(form, "Enter a username.");
		gtk_widget_grab_focus(form->user_entry);
		return;
	}

	set_message(form, NULL);
	porter_form_set_busy(form, TRUE);
	form->submit(form, user, gtk_editable_get_text(GTK_EDITABLE(form->password_entry)),
	             selected_session(form), form->handler_data);
}

static void
on_user_activate(GtkEntry *entry, PorterForm *form)
{
	gtk_widget_grab_focus(form->password_entry);
}

static void
on_password_activate(GtkPasswordEntry *entry, PorterForm *form)
{
	submit(form);
}

static void
on_submit_clicked(GtkButton *button, PorterForm *form)
{
	submit(form);
}

static void
on_password_changed(GtkEditable *editable, PorterForm *form)
{
	if (*gtk_editable_get_text(editable) != '\0')
		set_message(form, NULL);
}

static void
on_power_clicked(GtkButton *button, PorterForm *form)
{
	PorterPowerAction action = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "porter-action"));
	if (form->power != NULL)
		form->power(form, action, form->handler_data);
}

static GtkWidget *
build_session_dropdown(PorterForm *form, const char *session_id)
{
	g_autoptr(GtkStringList) names = gtk_string_list_new(NULL);
	guint selected = 0;

	if (form->mode == PORTER_MODE_LOCK) {
		form->lock_session = porter_sessions_find(form->sessions, session_id);
		const char *name = form->lock_session != NULL ? form->lock_session->name
		                 : session_id != NULL         ? session_id
		                                              : "Current session";
		gtk_string_list_append(names, name);
	} else if (form->sessions->len == 0) {
		gtk_string_list_append(names, "No sessions found");
	} else {
		for (guint i = 0; i < form->sessions->len; i++) {
			const PorterSession *session = g_ptr_array_index(form->sessions, i);
			gtk_string_list_append(names, session->name);
			if (session_id != NULL && g_str_equal(session->id, session_id))
				selected = i;
		}
	}

	GtkWidget *dropdown = gtk_drop_down_new(G_LIST_MODEL(g_steal_pointer(&names)), NULL);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(dropdown), selected);
	gtk_accessible_update_property(GTK_ACCESSIBLE(dropdown), GTK_ACCESSIBLE_PROPERTY_LABEL,
	                               "Session", -1);
	return dropdown;
}

static GtkWidget *
build_power_button(PorterForm *form, PorterPowerAction action)
{
	GtkWidget *button = gtk_button_new_from_icon_name(porter_power_icon(action));
	gtk_widget_add_css_class(button, "flat");
	gtk_widget_add_css_class(button, "circular");
	gtk_widget_add_css_class(button, "porter-power");
	gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL,
	                               porter_power_label(action), -1);
	/* Popups (tooltips) can't show on session-lock surfaces. */
	if (form->mode == PORTER_MODE_GREET)
		gtk_widget_set_tooltip_text(button, porter_power_label(action));
	g_object_set_data(G_OBJECT(button), "porter-action", GINT_TO_POINTER(action));
	g_signal_connect(button, "clicked", G_CALLBACK(on_power_clicked), form);
	return button;
}

PorterForm *
porter_form_new(PorterMode mode, const PorterConfig *config, GPtrArray *sessions,
                const char *user, const char *session_id)
{
	PorterForm *form = g_new0(PorterForm, 1);
	form->mode = mode;
	form->sessions = sessions;
	form->time_format = g_strdup(config->time_format);
	form->date_format = g_strdup(config->date_format);

	form->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	g_object_ref_sink(form->root);
	gtk_widget_add_css_class(form->root, "porter-form");
	gtk_widget_set_halign(form->root, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(form->root, GTK_ALIGN_CENTER);

	form->clock = gtk_label_new(NULL);
	gtk_widget_add_css_class(form->clock, "porter-clock");
	gtk_box_append(GTK_BOX(form->root), form->clock);

	form->date = gtk_label_new(NULL);
	gtk_widget_add_css_class(form->date, "porter-date");
	gtk_box_append(GTK_BOX(form->root), form->date);

	GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_widget_add_css_class(card, "porter-card");
	gtk_widget_set_size_request(card, 340, -1);
	gtk_box_append(GTK_BOX(form->root), card);

	form->user_entry = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(form->user_entry), "Username");
	gtk_editable_set_text(GTK_EDITABLE(form->user_entry), user != NULL ? user : "");
	gtk_editable_set_editable(GTK_EDITABLE(form->user_entry), mode == PORTER_MODE_GREET);
	gtk_accessible_update_property(GTK_ACCESSIBLE(form->user_entry), GTK_ACCESSIBLE_PROPERTY_LABEL,
	                               "Username", -1);
	g_signal_connect(form->user_entry, "activate", G_CALLBACK(on_user_activate), form);
	gtk_box_append(GTK_BOX(card), form->user_entry);

	form->password_entry = gtk_password_entry_new();
	gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(form->password_entry), TRUE);
	g_object_set(form->password_entry, "placeholder-text", "Password", NULL);
	g_signal_connect(form->password_entry, "activate", G_CALLBACK(on_password_activate), form);
	g_signal_connect(form->password_entry, "changed", G_CALLBACK(on_password_changed), form);
	gtk_box_append(GTK_BOX(card), form->password_entry);

	form->session_dropdown = build_session_dropdown(form, session_id);
	gtk_box_append(GTK_BOX(card), form->session_dropdown);

	form->error_label = gtk_label_new(NULL);
	gtk_widget_add_css_class(form->error_label, "porter-error");
	gtk_label_set_ellipsize(GTK_LABEL(form->error_label), PANGO_ELLIPSIZE_END);
	gtk_label_set_xalign(GTK_LABEL(form->error_label), 0);
	set_message(form, NULL);
	gtk_box_append(GTK_BOX(card), form->error_label);

	GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	gtk_widget_set_margin_top(actions, 4);
	gtk_box_append(GTK_BOX(card), actions);
	for (int i = 0; i < PORTER_POWER_N_ACTIONS; i++) {
		form->power_sensitive[i] = TRUE;
		form->power_buttons[i] = build_power_button(form, i);
		gtk_box_append(GTK_BOX(actions), form->power_buttons[i]);
	}
	form->submit_button = gtk_button_new_with_label(mode == PORTER_MODE_GREET ? "Log in" : "Unlock");
	gtk_widget_add_css_class(form->submit_button, "suggested-action");
	gtk_widget_add_css_class(form->submit_button, "porter-submit");
	gtk_widget_set_hexpand(form->submit_button, TRUE);
	gtk_widget_set_halign(form->submit_button, GTK_ALIGN_END);
	g_signal_connect(form->submit_button, "clicked", G_CALLBACK(on_submit_clicked), form);
	gtk_box_append(GTK_BOX(actions), form->submit_button);

	update_clock(form);
	form->clock_source = g_timeout_add_seconds(1, update_clock, form);
	update_sensitivity(form);
	return form;
}

void
porter_form_free(PorterForm *form)
{
	if (form == NULL)
		return;
	g_clear_handle_id(&form->clock_source, g_source_remove);
	g_clear_object(&form->root);
	g_free(form->time_format);
	g_free(form->date_format);
	g_free(form);
}

void
porter_form_set_handlers(PorterForm *form, PorterSubmitFunc submit, PorterPowerFunc power,
                         gpointer data)
{
	form->submit = submit;
	form->power = power;
	form->handler_data = data;
}

GtkWidget *
porter_form_get_widget(PorterForm *form)
{
	return form->root;
}

void
porter_form_focus(PorterForm *form)
{
	gboolean need_user = form->mode == PORTER_MODE_GREET &&
	                     *gtk_editable_get_text(GTK_EDITABLE(form->user_entry)) == '\0';
	gtk_widget_grab_focus(need_user ? form->user_entry : form->password_entry);
}

gboolean
porter_form_handle_key(PorterForm *form, guint keyval, GdkModifierType state)
{
	if (form->busy || (state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)))
		return FALSE;

	/* The form's window isn't the active one, so ask which entry holds
	 * focus within it (GtkEntry delegates focus to its inner GtkText). */
	GtkEditable *user = GTK_EDITABLE(form->user_entry);
	gboolean to_user = form->mode == PORTER_MODE_GREET &&
	                   (gtk_widget_is_focus(GTK_WIDGET(gtk_editable_get_delegate(user))) ||
	                    *gtk_editable_get_text(user) == '\0');
	GtkEditable *target = to_user ? user : GTK_EDITABLE(form->password_entry);
	int length = g_utf8_strlen(gtk_editable_get_text(target), -1);

	switch (keyval) {
	case GDK_KEY_Return:
	case GDK_KEY_KP_Enter:
	case GDK_KEY_ISO_Enter:
		if (to_user)
			gtk_widget_grab_focus(form->password_entry);
		else
			submit(form);
		return TRUE;
	case GDK_KEY_BackSpace:
		if (length > 0)
			gtk_editable_delete_text(target, length - 1, length);
		return TRUE;
	case GDK_KEY_Escape:
		gtk_editable_set_text(target, "");
		return TRUE;
	default: {
		gunichar c = gdk_keyval_to_unicode(keyval);
		if (c == 0 || !g_unichar_isprint(c))
			return FALSE;
		char utf8[6];
		int position = length;
		gtk_editable_insert_text(target, utf8, g_unichar_to_utf8(c, utf8), &position);
		return TRUE;
	}
	}
}

void
porter_form_set_busy(PorterForm *form, gboolean busy)
{
	form->busy = busy;
	update_sensitivity(form);
}

void
porter_form_show_message(PorterForm *form, const char *message)
{
	set_message(form, message);
}

void
porter_form_fail(PorterForm *form, const char *message)
{
	set_message(form, message);
	gtk_editable_set_text(GTK_EDITABLE(form->password_entry), "");
	porter_form_set_busy(form, FALSE);
	porter_form_focus(form);
}

void
porter_form_set_power_sensitive(PorterForm *form, PorterPowerAction action, gboolean sensitive)
{
	form->power_sensitive[action] = sensitive;
	update_sensitivity(form);
}
