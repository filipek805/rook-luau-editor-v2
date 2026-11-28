#include "editor.h"
#include "checker.h"

#include <gtksourceview/gtksource.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#define ROOK_APP_NAME "Rook"
#define ROOK_VERSION "0.2.0"
#define ROOK_OUTPUT_LIMIT 5000

typedef struct _RookApp RookApp;
typedef struct _RookDocument RookDocument;

struct _RookDocument {
    RookApp *app;
    GtkSourceBuffer *buffer;
    GtkWidget *view;
    GtkWidget *page;
    GtkWidget *tab_label;
    char *path;
    unsigned int untitled_number;
    gboolean loading;
};

struct _RookApp {
    GtkApplication *application;
    GtkWidget *window;
    GtkWidget *notebook;
    GtkWidget *output_view;
    GtkWidget *status_label;
    GtkWidget *search_revealer;
    GtkWidget *search_entry;
    GtkWidget *replace_entry;
    GtkWidget *undo_button;
    GtkWidget *redo_button;
    GtkSourceSearchSettings *search_settings;
    GtkSourceSearchContext *search_context;
    GtkSourceStyleScheme *style_scheme;
    GtkSourceLanguage *language;
    unsigned int untitled_count;
};

static RookDocument *current_document(RookApp *app);
static void update_status(RookApp *app);
static gboolean save_document(RookDocument *doc, gboolean save_as);
static void close_document(RookDocument *doc, gboolean ask);
static void run_check(RookApp *app);

static void show_error(RookApp *app, const char *title, const char *message)
{
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(app->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", title);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", message);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

static void output_set(RookApp *app, const char *message)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->output_view));
    gtk_text_buffer_set_text(buffer, message != NULL ? message : "", -1);
}

static void document_free(gpointer data)
{
    RookDocument *doc = data;
    if (doc == NULL)
        return;

    g_clear_object(&doc->buffer);
    g_free(doc->path);
    g_free(doc);
}

static char *document_title(RookDocument *doc)
{
    const char *name = doc->path != NULL ? strrchr(doc->path, G_DIR_SEPARATOR) : NULL;
    char *untitled = doc->path == NULL
        ? g_strdup_printf("Untitled %u", doc->untitled_number) : NULL;
    name = name != NULL ? name + 1 : (doc->path != NULL ? doc->path : untitled);

    char *title = gtk_text_buffer_get_modified(GTK_TEXT_BUFFER(doc->buffer))
        ? g_strdup_printf("%s *", name) : g_strdup(name);
    g_free(untitled);
    return title;
}

static void update_document_label(RookDocument *doc)
{
    char *title = document_title(doc);
    gtk_label_set_text(GTK_LABEL(doc->tab_label), title);
    g_free(title);

    if (doc->app->notebook != NULL && current_document(doc->app) == doc) {
        char *window_title = g_strdup_printf("%s — %s", ROOK_APP_NAME,
                                             gtk_label_get_text(GTK_LABEL(doc->tab_label)));
        gtk_window_set_title(GTK_WINDOW(doc->app->window), window_title);
        g_free(window_title);
    }
}

static void update_status(RookApp *app)
{
    RookDocument *doc = current_document(app);
    if (doc == NULL) {
        gtk_label_set_text(GTK_LABEL(app->status_label), "No file open");
        if (app->undo_button != NULL)
            gtk_widget_set_sensitive(app->undo_button, FALSE);
        if (app->redo_button != NULL)
            gtk_widget_set_sensitive(app->redo_button, FALSE);
        return;
    }

    if (app->undo_button != NULL)
        gtk_widget_set_sensitive(app->undo_button, gtk_source_buffer_can_undo(doc->buffer));
    if (app->redo_button != NULL)
        gtk_widget_set_sensitive(app->redo_button, gtk_source_buffer_can_redo(doc->buffer));

    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_mark(GTK_TEXT_BUFFER(doc->buffer), &iter,
                                     gtk_text_buffer_get_insert(GTK_TEXT_BUFFER(doc->buffer)));

    char *status = g_strdup_printf("Ln %d, Col %d     UTF-8     Luau",
                                   gtk_text_iter_get_line(&iter) + 1,
                                   gtk_text_iter_get_line_offset(&iter) + 1);
    gtk_label_set_text(GTK_LABEL(app->status_label), status);
    g_free(status);
}

static RookDocument *current_document(RookApp *app)
{
    if (app->notebook == NULL)
        return NULL;

    int page_number = gtk_notebook_get_current_page(GTK_NOTEBOOK(app->notebook));
    if (page_number < 0)
        return NULL;

    GtkWidget *page = gtk_notebook_get_nth_page(GTK_NOTEBOOK(app->notebook), page_number);
    return page != NULL ? g_object_get_data(G_OBJECT(page), "rook-document") : NULL;
}

static void on_buffer_changed(GtkTextBuffer *buffer, gpointer user_data)
{
    (void)buffer;
    RookDocument *doc = user_data;
    if (!doc->loading) {
        update_document_label(doc);
        update_status(doc->app);
    }
}

static void on_mark_set(GtkTextBuffer *buffer, GtkTextIter *location,
                        GtkTextMark *mark, gpointer user_data)
{
    (void)buffer;
    (void)location;
    (void)mark;
    RookDocument *doc = user_data;
    if (current_document(doc->app) == doc)
        update_status(doc->app);
}

static char *data_path(const char *relative_path)
{
#ifdef ROOK_INSTALL_DATA_DIR
    char *installed = g_build_filename(ROOK_INSTALL_DATA_DIR, relative_path, NULL);
    if (g_file_test(installed, G_FILE_TEST_EXISTS))
        return installed;
    g_free(installed);
#endif

#ifdef ROOK_SOURCE_DATA_DIR
    char *source = g_build_filename(ROOK_SOURCE_DATA_DIR, relative_path, NULL);
    if (g_file_test(source, G_FILE_TEST_EXISTS))
        return source;
    g_free(source);
#endif

    char *cwd = g_get_current_dir();
    char *fallback = g_build_filename(cwd, "data", relative_path, NULL);
    g_free(cwd);
    return fallback;
}

static void configure_language_manager(RookApp *app)
{
    GtkSourceLanguageManager *manager = gtk_source_language_manager_get_default();
    const gchar *const *existing = gtk_source_language_manager_get_search_path(manager);
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    char *local_specs = data_path("language-specs");

    g_ptr_array_add(paths, local_specs);
    for (size_t i = 0; existing != NULL && existing[i] != NULL; ++i)
        g_ptr_array_add(paths, g_strdup(existing[i]));
    g_ptr_array_add(paths, NULL);

    gtk_source_language_manager_set_search_path(manager, (gchar **)paths->pdata);
    app->language = gtk_source_language_manager_get_language(manager, "luau");

    g_ptr_array_free(paths, TRUE);

    GtkSourceStyleSchemeManager *schemes = gtk_source_style_scheme_manager_get_default();
    const char *scheme_names[] = { "oblivion", "solarized-dark", "cobalt", "classic" };
    for (size_t i = 0; i < G_N_ELEMENTS(scheme_names); ++i) {
        app->style_scheme = gtk_source_style_scheme_manager_get_scheme(schemes, scheme_names[i]);
        if (app->style_scheme != NULL)
            break;
    }
}

static void document_setup_view(RookApp *app, RookDocument *doc)
{
    doc->buffer = gtk_source_buffer_new(NULL);
    gtk_source_buffer_set_highlight_matching_brackets(doc->buffer, TRUE);
    gtk_source_buffer_set_max_undo_levels(doc->buffer, 1000);
    if (app->language != NULL)
        gtk_source_buffer_set_language(doc->buffer, app->language);
    if (app->style_scheme != NULL)
        gtk_source_buffer_set_style_scheme(doc->buffer, app->style_scheme);

    doc->view = gtk_source_view_new_with_buffer(doc->buffer);
    gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(doc->view), TRUE);
    gtk_source_view_set_highlight_current_line(GTK_SOURCE_VIEW(doc->view), TRUE);
    gtk_source_view_set_auto_indent(GTK_SOURCE_VIEW(doc->view), TRUE);
    gtk_source_view_set_indent_on_tab(GTK_SOURCE_VIEW(doc->view), TRUE);
    gtk_source_view_set_indent_width(GTK_SOURCE_VIEW(doc->view), 4);
    gtk_source_view_set_tab_width(GTK_SOURCE_VIEW(doc->view), 4);
    gtk_source_view_set_insert_spaces_instead_of_tabs(GTK_SOURCE_VIEW(doc->view), TRUE);
    gtk_source_view_set_smart_home_end(GTK_SOURCE_VIEW(doc->view), GTK_SOURCE_SMART_HOME_END_BEFORE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(doc->view), GTK_WRAP_NONE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(doc->view), TRUE);

    GtkSourceCompletionWords *words = gtk_source_completion_words_new("Words in this file", NULL);
    gtk_source_completion_words_register(words, GTK_TEXT_BUFFER(doc->buffer));
    GError *completion_error = NULL;
    if (!gtk_source_completion_add_provider(
            gtk_source_view_get_completion(GTK_SOURCE_VIEW(doc->view)),
            GTK_SOURCE_COMPLETION_PROVIDER(words), &completion_error)) {
        g_warning("Could not register word completion: %s",
                  completion_error != NULL ? completion_error->message : "unknown error");
    }
    g_clear_error(&completion_error);
    g_object_unref(words);

    g_signal_connect(doc->buffer, "changed", G_CALLBACK(on_buffer_changed), doc);
    g_signal_connect(doc->buffer, "mark-set", G_CALLBACK(on_mark_set), doc);
}

static void close_button_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    close_document(user_data, TRUE);
}

static RookDocument *new_document(RookApp *app, const char *path, const char *contents)
{
    RookDocument *doc = g_new0(RookDocument, 1);
    doc->app = app;
    doc->path = path != NULL ? g_canonicalize_filename(path, NULL) : NULL;
    doc->untitled_number = doc->path == NULL ? ++app->untitled_count : 0;
    doc->loading = TRUE;

    document_setup_view(app, doc);
    if (contents != NULL)
        gtk_text_buffer_set_text(GTK_TEXT_BUFFER(doc->buffer), contents, -1);
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(doc->buffer), FALSE);
    doc->loading = FALSE;

    GtkWidget *scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroller), doc->view);
    doc->page = scroller;
    g_object_set_data_full(G_OBJECT(scroller), "rook-document", doc, document_free);

    GtkWidget *tab = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    doc->tab_label = gtk_label_new(NULL);
    gtk_widget_set_halign(doc->tab_label, GTK_ALIGN_START);
    GtkWidget *close = gtk_button_new_with_label("×");
    gtk_button_set_relief(GTK_BUTTON(close), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(close, FALSE);
    gtk_widget_set_size_request(close, 22, 22);
    gtk_widget_set_tooltip_text(close, "Close tab");
    gtk_box_pack_start(GTK_BOX(tab), doc->tab_label, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(tab), close, FALSE, FALSE, 0);
    g_signal_connect(close, "clicked", G_CALLBACK(close_button_clicked), doc);

    update_document_label(doc);
    int page_number = gtk_notebook_append_page(GTK_NOTEBOOK(app->notebook), scroller, tab);
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(app->notebook), scroller, TRUE);
    gtk_widget_show_all(scroller);
    gtk_widget_show_all(tab);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(app->notebook), page_number);
    update_status(app);
    return doc;
}

static gboolean confirm_close(RookDocument *doc)
{
    if (!gtk_text_buffer_get_modified(GTK_TEXT_BUFFER(doc->buffer)))
        return TRUE;

    char *name = doc->path != NULL ? g_path_get_basename(doc->path) : g_strdup("Untitled");
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(doc->app->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "Save changes to %s?", name);
    gtk_dialog_add_buttons(GTK_DIALOG(dialog),
                           "Cancel", GTK_RESPONSE_CANCEL,
                           "Discard", GTK_RESPONSE_REJECT,
                           "Save", GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);

    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    g_free(name);

    if (response == GTK_RESPONSE_ACCEPT)
        return save_document(doc, FALSE);

    return response == GTK_RESPONSE_REJECT;
}

static void close_document(RookDocument *doc, gboolean ask)
{
    if (doc == NULL)
        return;
    if (ask && !confirm_close(doc))
        return;

    RookApp *app = doc->app;
    int page_number = gtk_notebook_page_num(GTK_NOTEBOOK(app->notebook), doc->page);
    if (page_number >= 0)
        gtk_notebook_remove_page(GTK_NOTEBOOK(app->notebook), page_number);

    if (gtk_notebook_get_n_pages(GTK_NOTEBOOK(app->notebook)) == 0)
        new_document(app, NULL, NULL);
    update_status(app);
}

static gboolean save_document(RookDocument *doc, gboolean save_as)
{
    if (doc == NULL)
        return FALSE;

    char *chosen_path = NULL;
    if (save_as || doc->path == NULL) {
        GtkWidget *dialog = gtk_file_chooser_dialog_new(
            "Save Luau Script", GTK_WINDOW(doc->app->window),
            GTK_FILE_CHOOSER_ACTION_SAVE, "Cancel", GTK_RESPONSE_CANCEL,
            "Save", GTK_RESPONSE_ACCEPT, NULL);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), "Script.luau");

        GtkFileFilter *filter = gtk_file_filter_new();
        gtk_file_filter_set_name(filter, "Luau source files");
        gtk_file_filter_add_pattern(filter, "*.luau");
        gtk_file_filter_add_pattern(filter, "*.lua");
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);

        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
            chosen_path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        gtk_widget_destroy(dialog);
        if (chosen_path == NULL)
            return FALSE;
    } else {
        chosen_path = g_strdup(doc->path);
    }

    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(doc->buffer), &start, &end);
    char *contents = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(doc->buffer), &start, &end, FALSE);
    GError *error = NULL;
    gboolean saved = g_file_set_contents(chosen_path, contents, -1, &error);
    g_free(contents);

    if (!saved) {
        show_error(doc->app, "Could not save file", error != NULL ? error->message : "Unknown file error");
        g_clear_error(&error);
        g_free(chosen_path);
        return FALSE;
    }

    g_free(doc->path);
    doc->path = g_canonicalize_filename(chosen_path, NULL);
    g_free(chosen_path);
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(doc->buffer), FALSE);
    update_document_label(doc);
    return TRUE;
}

static void open_file_path(RookApp *app, const char *path)
{
    char *canonical = g_canonicalize_filename(path, NULL);
    int page_count = gtk_notebook_get_n_pages(GTK_NOTEBOOK(app->notebook));
    for (int i = 0; i < page_count; ++i) {
        GtkWidget *page = gtk_notebook_get_nth_page(GTK_NOTEBOOK(app->notebook), i);
        RookDocument *existing = g_object_get_data(G_OBJECT(page), "rook-document");
        if (existing != NULL && existing->path != NULL && g_strcmp0(existing->path, canonical) == 0) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(app->notebook), i);
            g_free(canonical);
            return;
        }
    }

    gchar *contents = NULL;
    gsize length = 0;
    GError *error = NULL;
    if (!g_file_get_contents(canonical, &contents, &length, &error)) {
        show_error(app, "Could not open file", error != NULL ? error->message : "Unknown file error");
        g_clear_error(&error);
        g_free(canonical);
        return;
    }

    char *valid_contents = g_utf8_make_valid(contents, (gssize)length);
    new_document(app, canonical, valid_contents);
    g_free(valid_contents);
    g_free(contents);
    g_free(canonical);
}

static void on_new_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    new_document(user_data, NULL, NULL);
}

static void on_open_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    RookApp *app = user_data;
    GtkWidget *dialog = gtk_file_chooser_dialog_new(
        "Open Luau Script", GTK_WINDOW(app->window), GTK_FILE_CHOOSER_ACTION_OPEN,
        "Cancel", GTK_RESPONSE_CANCEL, "Open", GTK_RESPONSE_ACCEPT, NULL);

    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Luau source files");
    gtk_file_filter_add_pattern(filter, "*.luau");
    gtk_file_filter_add_pattern(filter, "*.lua");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), filter);
    GtkFileFilter *all_files = gtk_file_filter_new();
    gtk_file_filter_set_name(all_files, "All files");
    gtk_file_filter_add_pattern(all_files, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all_files);

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        if (path != NULL) {
            open_file_path(app, path);
            g_free(path);
        }
    }
    gtk_widget_destroy(dialog);
}

static void on_undo_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    RookDocument *doc = current_document(user_data);
    if (doc != NULL && gtk_source_buffer_can_undo(doc->buffer))
        gtk_source_buffer_undo(doc->buffer);
}

static void on_redo_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    RookDocument *doc = current_document(user_data);
    if (doc != NULL && gtk_source_buffer_can_redo(doc->buffer))
        gtk_source_buffer_redo(doc->buffer);
}

static void on_save_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    save_document(current_document(user_data), FALSE);
}

static void on_save_as_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    save_document(current_document(user_data), TRUE);
}

static void update_search_context(RookApp *app)
{
    g_clear_object(&app->search_context);
    g_clear_object(&app->search_settings);

    RookDocument *doc = current_document(app);
    if (doc == NULL)
        return;

    app->search_settings = gtk_source_search_settings_new();
    gtk_source_search_settings_set_case_sensitive(app->search_settings, FALSE);
    gtk_source_search_settings_set_wrap_around(app->search_settings, TRUE);
    gtk_source_search_settings_set_regex_enabled(app->search_settings, FALSE);
    app->search_context = gtk_source_search_context_new(doc->buffer, app->search_settings);
    gtk_source_search_context_set_highlight(app->search_context, TRUE);
    const char *query = gtk_entry_get_text(GTK_ENTRY(app->search_entry));
    gtk_source_search_settings_set_search_text(app->search_settings, query);
}

static void on_switch_page(GtkNotebook *notebook, GtkWidget *page,
                           guint page_number, gpointer user_data)
{
    (void)notebook;
    (void)page;
    (void)page_number;
    RookApp *app = user_data;
    update_search_context(app);
    RookDocument *doc = current_document(app);
    if (doc != NULL)
        update_document_label(doc);
    update_status(app);
}

static void on_search_changed(GtkEditable *editable, gpointer user_data)
{
    (void)editable;
    RookApp *app = user_data;
    if (app->search_settings != NULL)
        gtk_source_search_settings_set_search_text(
            app->search_settings, gtk_entry_get_text(GTK_ENTRY(app->search_entry)));
}

static void find_match(RookApp *app, gboolean backwards)
{
    if (app->search_context == NULL)
        update_search_context(app);
    if (app->search_context == NULL)
        return;

    const char *query = gtk_entry_get_text(GTK_ENTRY(app->search_entry));
    if (query == NULL || *query == '\0')
        return;

    RookDocument *doc = current_document(app);
    if (doc == NULL)
        return;

    GtkTextIter current;
    GtkTextIter match_start;
    GtkTextIter match_end;
    gboolean wrapped = FALSE;
    gtk_text_buffer_get_iter_at_mark(GTK_TEXT_BUFFER(doc->buffer), &current,
                                     gtk_text_buffer_get_insert(GTK_TEXT_BUFFER(doc->buffer)));

    gboolean found = backwards
        ? gtk_source_search_context_backward(app->search_context, &current,
                                             &match_start, &match_end, &wrapped)
        : gtk_source_search_context_forward(app->search_context, &current,
                                            &match_start, &match_end, &wrapped);

    if (!found) {
        gtk_label_set_text(GTK_LABEL(app->status_label), "No match found");
        return;
    }

    gtk_text_buffer_select_range(GTK_TEXT_BUFFER(doc->buffer), &match_start, &match_end);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(doc->view), &match_start,
                                 0.15, FALSE, 0.0, 0.0);
    update_status(app);
}

static void on_find_next(GtkButton *button, gpointer user_data)
{
    (void)button;
    find_match(user_data, FALSE);
}

static void on_search_activate(GtkEntry *entry, gpointer user_data)
{
    (void)entry;
    find_match(user_data, FALSE);
}

static void on_find_previous(GtkButton *button, gpointer user_data)
{
    (void)button;
    find_match(user_data, TRUE);
}

static void on_replace_all(GtkButton *button, gpointer user_data)
{
    (void)button;
    RookApp *app = user_data;
    if (app->search_context == NULL)
        update_search_context(app);
    if (app->search_context == NULL)
        return;

    const char *query = gtk_entry_get_text(GTK_ENTRY(app->search_entry));
    const char *replacement = gtk_entry_get_text(GTK_ENTRY(app->replace_entry));
    if (query == NULL || *query == '\0')
        return;

    GError *error = NULL;
    guint replaced = gtk_source_search_context_replace_all(
        app->search_context, replacement, -1, &error);
    if (error != NULL) {
        show_error(app, "Replace failed", error->message);
        g_clear_error(&error);
        return;
    }

    char *message = g_strdup_printf("Replaced %u occurrence(s).", replaced);
    gtk_label_set_text(GTK_LABEL(app->status_label), message);
    g_free(message);
}

static void on_find_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    RookApp *app = user_data;
    gtk_revealer_set_reveal_child(GTK_REVEALER(app->search_revealer), TRUE);
    update_search_context(app);
    gtk_widget_grab_focus(app->search_entry);
}

static void on_search_close(GtkButton *button, gpointer user_data)
{
    (void)button;
    RookApp *app = user_data;
    gtk_revealer_set_reveal_child(GTK_REVEALER(app->search_revealer), FALSE);
    RookDocument *doc = current_document(app);
    if (doc != NULL)
        gtk_widget_grab_focus(doc->view);
}

static void on_goto_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    RookApp *app = user_data;
    RookDocument *doc = current_document(app);
    if (doc == NULL)
        return;

    GtkWidget *dialog = gtk_dialog_new_with_buttons(
        "Go to Line", GTK_WINDOW(app->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "Cancel", GTK_RESPONSE_CANCEL, "Go", GTK_RESPONSE_ACCEPT, NULL);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Line number");
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    gtk_box_pack_start(GTK_BOX(area), entry, FALSE, FALSE, 0);
    gtk_widget_show_all(dialog);

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        const char *value = gtk_entry_get_text(GTK_ENTRY(entry));
        char *end = NULL;
        long line = g_ascii_strtoll(value, &end, 10);
        if (value[0] != '\0' && end != value && *end == '\0' && line > 0) {
            GtkTextIter iter;
            gtk_text_buffer_get_iter_at_line(GTK_TEXT_BUFFER(doc->buffer), &iter,
                                             (gint)MIN(line - 1, G_MAXINT));
            gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(doc->buffer), &iter);
            gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(doc->view), &iter,
                                         0.15, FALSE, 0.0, 0.0);
            update_status(app);
        }
    }
    gtk_widget_destroy(dialog);
}

static void insert_snippet(RookApp *app, const char *snippet)
{
    RookDocument *doc = current_document(app);
    if (doc == NULL)
        return;

    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_mark(GTK_TEXT_BUFFER(doc->buffer), &iter,
                                     gtk_text_buffer_get_insert(GTK_TEXT_BUFFER(doc->buffer)));
    gtk_text_buffer_insert(GTK_TEXT_BUFFER(doc->buffer), &iter, snippet, -1);
    gtk_widget_grab_focus(doc->view);
}

static void on_snippet_activate(GtkMenuItem *item, gpointer user_data)
{
    RookApp *app = g_object_get_data(G_OBJECT(item), "rook-app");
    const char *snippet = user_data;
    insert_snippet(app, snippet);
}

static GtkWidget *make_snippet_menu(RookApp *app)
{
    static const struct {
        const char *label;
        const char *source;
    } snippets[] = {
        { "Get a service", "local Players = game:GetService(\"Players\")\n" },
        { "Local player", "local Players = game:GetService(\"Players\")\nlocal player = Players.LocalPlayer\n" },
        { "Character with wait", "local player = game:GetService(\"Players\").LocalPlayer\nlocal character = player.Character or player.CharacterAdded:Wait()\n" },
        { "RemoteEvent connection", "local remote = game:GetService(\"ReplicatedStorage\"):WaitForChild(\"RemoteEvent\")\n\nremote.OnServerEvent:Connect(function(player, ...)\n\t\nend)\n" },
        { "Typed function", "local function update(value: number): number\n\treturn value\nend\n" },
        { "Protected call", "local ok, result = pcall(function()\n\t\nend)\n\nif not ok then\n\twarn(result)\nend\n" }
    };

    GtkWidget *menu = gtk_menu_new();
    for (size_t i = 0; i < G_N_ELEMENTS(snippets); ++i) {
        GtkWidget *item = gtk_menu_item_new_with_label(snippets[i].label);
        g_object_set_data(G_OBJECT(item), "rook-app", app);
        g_signal_connect(item, "activate", G_CALLBACK(on_snippet_activate),
                         (gpointer)snippets[i].source);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    }
    gtk_widget_show_all(menu);
    return menu;
}

static void on_clear_output(GtkButton *button, gpointer user_data)
{
    (void)button;
    output_set(user_data, "");
}

static void run_check(RookApp *app)
{
    RookDocument *doc = current_document(app);
    if (doc == NULL)
        return;

    GtkTextIter start;
    GtkTextIter end;
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(doc->buffer), &start, &end);
    char *source = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(doc->buffer), &start, &end, FALSE);

    char *compiler = g_find_program_in_path("luau-compile");
    if (compiler != NULL) {
        GError *error = NULL;
        char *temporary_path = NULL;
        int fd = g_file_open_tmp("rook-check-XXXXXX", &temporary_path, &error);
        if (fd < 0) {
            show_error(app, "Could not create temporary file",
                       error != NULL ? error->message : "Unknown error");
            g_clear_error(&error);
            g_free(compiler);
            g_free(source);
            return;
        }
        close(fd);

        if (!g_file_set_contents(temporary_path, source, -1, &error)) {
            show_error(app, "Could not write temporary file",
                       error != NULL ? error->message : "Unknown error");
            g_clear_error(&error);
            g_remove(temporary_path);
            g_free(temporary_path);
            g_free(compiler);
            g_free(source);
            return;
        }

        char *argv[] = { compiler, temporary_path, NULL };
        char *stdout_text = NULL;
        char *stderr_text = NULL;
        int wait_status = 0;
        gboolean spawned = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH,
                                        NULL, NULL, &stdout_text, &stderr_text,
                                        &wait_status, &error);
        g_remove(temporary_path);
        g_free(temporary_path);
        g_free(compiler);
        g_free(source);

        if (!spawned) {
            show_error(app, "Luau compiler could not start",
                       error != NULL ? error->message : "Unknown process error");
            g_clear_error(&error);
            g_free(stdout_text);
            g_free(stderr_text);
            return;
        }

        gboolean success = g_spawn_check_wait_status(wait_status, NULL);
        const char *detail = stderr_text != NULL && *stderr_text != '\0'
            ? stderr_text : (stdout_text != NULL ? stdout_text : "");
        char *short_detail = g_strndup(detail, ROOK_OUTPUT_LIMIT);
        char *message = success
            ? g_strdup_printf("Luau compiler: success\n\n%s", *short_detail != '\0' ? short_detail : "No compiler output.")
            : g_strdup_printf("Luau compiler: failed\n\n%s", *short_detail != '\0' ? short_detail : "The compiler returned an error.");
        if (strlen(detail) > ROOK_OUTPUT_LIMIT) {
            char *expanded = g_strconcat(message, "\n\n[Output shortened]", NULL);
            g_free(message);
            message = expanded;
        }
        output_set(app, message);
        gtk_label_set_text(GTK_LABEL(app->status_label), success ? "Compile successful" : "Compile failed");

        g_free(message);
        g_free(short_detail);
        g_free(stdout_text);
        g_free(stderr_text);
        return;
    }

    g_free(source);
    RookCheckResult result = {0};
    GtkTextIter begin;
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(doc->buffer), &begin, &end);
    char *check_source = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(doc->buffer), &begin, &end, FALSE);
    rook_check_structure(check_source, &result);
    g_free(check_source);

    GString *report = g_string_new(NULL);
    if (result.count == 0) {
        g_string_append(report, "No structural issues found.\n\n");
    } else {
        g_string_append_printf(report, "%zu structural issue(s) found:\n\n", result.count);
        for (size_t i = 0; i < result.count; ++i) {
            g_string_append_printf(report, "%zu:%zu  %s\n",
                                   result.items[i].line, result.items[i].column,
                                   result.items[i].message);
        }
    }
    g_string_append(report,
        "\nThis fallback checks delimiters and string/comment boundaries; it is not a full Luau parser.\n"
        "Install the official Luau CLI and put 'luau-compile' on PATH for compiler-backed checks.");
    output_set(app, report->str);
    gtk_label_set_text(GTK_LABEL(app->status_label),
                       result.count == 0 ? "Structural check passed" : "Structural issues found");
    g_string_free(report, TRUE);
    rook_check_result_clear(&result);
}

static void on_check_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    run_check(user_data);
}

static GtkWidget *icon_button(const char *icon, const char *tooltip,
                              GCallback callback, RookApp *app)
{
    GtkWidget *button = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(button, tooltip);
    gtk_widget_set_focus_on_click(button, FALSE);
    g_signal_connect(button, "clicked", callback, app);
    return button;
}

static void add_accelerator(GtkWindow *window, GtkAccelGroup *group,
                            GtkWidget *widget, guint key, GdkModifierType modifiers)
{
    gtk_widget_add_accelerator(widget, "clicked", group, key, modifiers, GTK_ACCEL_VISIBLE);
    (void)window;
}

static gboolean on_window_delete(GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
    (void)widget;
    (void)event;
    RookApp *app = user_data;

    for (int i = gtk_notebook_get_n_pages(GTK_NOTEBOOK(app->notebook)) - 1; i >= 0; --i) {
        GtkWidget *page = gtk_notebook_get_nth_page(GTK_NOTEBOOK(app->notebook), i);
        RookDocument *doc = g_object_get_data(G_OBJECT(page), "rook-document");
        if (doc != NULL && !confirm_close(doc))
            return TRUE;
    }
    return FALSE;
}

static void load_css(void)
{
    char *path = data_path("rook.css");
    GtkCssProvider *provider = gtk_css_provider_new();
    GError *error = NULL;
    if (gtk_css_provider_load_from_path(provider, path, &error)) {
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    } else if (error != NULL) {
        g_warning("Could not load Rook stylesheet: %s", error->message);
    }
    g_clear_error(&error);
    g_object_unref(provider);
    g_free(path);
}

static void app_free(gpointer data)
{
    RookApp *app = data;
    g_clear_object(&app->search_context);
    g_clear_object(&app->search_settings);
    g_free(app);
}

void rook_editor_activate(GtkApplication *application, gpointer user_data)
{
    (void)user_data;
    RookApp *app = g_new0(RookApp, 1);
    app->application = application;

    configure_language_manager(app);
    load_css();

    app->window = gtk_application_window_new(application);
    gtk_window_set_title(GTK_WINDOW(app->window), ROOK_APP_NAME);
    gtk_window_set_default_size(GTK_WINDOW(app->window), 1120, 740);
    gtk_window_set_position(GTK_WINDOW(app->window), GTK_WIN_POS_CENTER);
    g_object_set_data_full(G_OBJECT(app->window), "rook-app", app, app_free);

    GtkWidget *header = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(header), TRUE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(header), "Rook");
    gtk_header_bar_set_subtitle(GTK_HEADER_BAR(header), "Luau workspace");
    gtk_window_set_titlebar(GTK_WINDOW(app->window), header);

    GtkWidget *new_button = icon_button("document-new-symbolic", "New file (Ctrl+N)",
                                        G_CALLBACK(on_new_clicked), app);
    GtkWidget *open_button = icon_button("document-open-symbolic", "Open file (Ctrl+O)",
                                         G_CALLBACK(on_open_clicked), app);
    GtkWidget *save_button = icon_button("document-save-symbolic", "Save (Ctrl+S)",
                                         G_CALLBACK(on_save_clicked), app);
    GtkWidget *save_as_button = icon_button("document-save-as-symbolic", "Save as (Ctrl+Shift+S)",
                                            G_CALLBACK(on_save_as_clicked), app);
    app->undo_button = icon_button("edit-undo-symbolic", "Undo", G_CALLBACK(on_undo_clicked), app);
    app->redo_button = icon_button("edit-redo-symbolic", "Redo", G_CALLBACK(on_redo_clicked), app);
    GtkWidget *find_button = icon_button("edit-find-symbolic", "Find and replace (Ctrl+F)",
                                         G_CALLBACK(on_find_clicked), app);
    GtkWidget *goto_button = icon_button("go-jump-symbolic", "Go to line (Ctrl+L)",
                                         G_CALLBACK(on_goto_clicked), app);
    GtkWidget *check_button = icon_button("system-run-symbolic", "Check Luau (F5)",
                                          G_CALLBACK(on_check_clicked), app);

    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), new_button);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), open_button);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), save_button);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), save_as_button);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), app->undo_button);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), app->redo_button);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), find_button);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), goto_button);

    GtkWidget *snippet_button = gtk_menu_button_new();
    GtkWidget *snippet_image = gtk_image_new_from_icon_name("insert-text-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_button_set_image(GTK_BUTTON(snippet_button), snippet_image);
    gtk_button_set_always_show_image(GTK_BUTTON(snippet_button), TRUE);
    gtk_menu_button_set_popup(GTK_MENU_BUTTON(snippet_button), make_snippet_menu(app));
    gtk_widget_set_tooltip_text(snippet_button, "Insert a Luau snippet");
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), snippet_button);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), check_button);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(app->window), root);

    app->search_revealer = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(app->search_revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    GtkWidget *search_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_start(search_row, 10);
    gtk_widget_set_margin_end(search_row, 10);
    gtk_widget_set_margin_top(search_row, 7);
    gtk_widget_set_margin_bottom(search_row, 7);
    gtk_style_context_add_class(gtk_widget_get_style_context(search_row), "rook-search");
    app->search_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->search_entry), "Find");
    gtk_widget_set_size_request(app->search_entry, 220, -1);
    app->replace_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->replace_entry), "Replace with");
    gtk_widget_set_size_request(app->replace_entry, 190, -1);
    GtkWidget *previous_button = gtk_button_new_with_label("Previous");
    GtkWidget *next_button = gtk_button_new_with_label("Next");
    GtkWidget *replace_button = gtk_button_new_with_label("Replace all");
    GtkWidget *close_search = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(close_search, "Close search");
    gtk_box_pack_start(GTK_BOX(search_row), app->search_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(search_row), previous_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(search_row), next_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(search_row), app->replace_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(search_row), replace_button, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(search_row), close_search, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(app->search_revealer), search_row);
    gtk_box_pack_start(GTK_BOX(root), app->search_revealer, FALSE, FALSE, 0);

    g_signal_connect(app->search_entry, "changed", G_CALLBACK(on_search_changed), app);
    g_signal_connect(previous_button, "clicked", G_CALLBACK(on_find_previous), app);
    g_signal_connect(next_button, "clicked", G_CALLBACK(on_find_next), app);
    g_signal_connect(replace_button, "clicked", G_CALLBACK(on_replace_all), app);
    g_signal_connect(close_search, "clicked", G_CALLBACK(on_search_close), app);
    g_signal_connect(app->search_entry, "activate", G_CALLBACK(on_search_activate), app);

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_vexpand(paned, TRUE);
    app->notebook = gtk_notebook_new();
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(app->notebook), TRUE);
    gtk_notebook_set_tab_pos(GTK_NOTEBOOK(app->notebook), GTK_POS_TOP);
    gtk_paned_pack1(GTK_PANED(paned), app->notebook, TRUE, FALSE);

    GtkWidget *output_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(output_box, -1, 142);
    GtkWidget *output_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_start(output_header, 10);
    gtk_widget_set_margin_end(output_header, 7);
    gtk_widget_set_margin_top(output_header, 5);
    gtk_widget_set_margin_bottom(output_header, 5);
    GtkWidget *output_title = gtk_label_new("OUTPUT");
    gtk_widget_set_halign(output_title, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(output_title), "rook-panel-title");
    GtkWidget *clear_button = gtk_button_new_with_label("Clear");
    gtk_button_set_relief(GTK_BUTTON(clear_button), GTK_RELIEF_NONE);
    gtk_box_pack_start(GTK_BOX(output_header), output_title, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(output_header), clear_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(output_box), output_header, FALSE, FALSE, 0);

    GtkWidget *output_scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(output_scroller),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    app->output_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(app->output_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(app->output_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(app->output_view), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(app->output_view), 10);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(app->output_view), 10);
    gtk_style_context_add_class(gtk_widget_get_style_context(app->output_view), "rook-output");
    gtk_container_add(GTK_CONTAINER(output_scroller), app->output_view);
    gtk_box_pack_start(GTK_BOX(output_box), output_scroller, TRUE, TRUE, 0);
    gtk_paned_pack2(GTK_PANED(paned), output_box, FALSE, FALSE);
    gtk_paned_set_position(GTK_PANED(paned), 525);
    gtk_box_pack_start(GTK_BOX(root), paned, TRUE, TRUE, 0);
    g_signal_connect(clear_button, "clicked", G_CALLBACK(on_clear_output), app);

    GtkWidget *status_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(status_row), "rook-status");
    gtk_widget_set_margin_start(status_row, 11);
    gtk_widget_set_margin_end(status_row, 11);
    gtk_widget_set_margin_top(status_row, 5);
    gtk_widget_set_margin_bottom(status_row, 5);
    app->status_label = gtk_label_new("Ready");
    gtk_widget_set_halign(app->status_label, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(status_row), app->status_label, TRUE, TRUE, 0);
    char *version_text = g_strdup_printf("ROOK %s", ROOK_VERSION);
    GtkWidget *version_label = gtk_label_new(version_text);
    g_free(version_text);
    gtk_style_context_add_class(gtk_widget_get_style_context(version_label), "rook-muted");
    gtk_box_pack_end(GTK_BOX(status_row), version_label, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(root), status_row, FALSE, FALSE, 0);

    g_signal_connect(app->notebook, "switch-page", G_CALLBACK(on_switch_page), app);
    g_signal_connect(app->window, "delete-event", G_CALLBACK(on_window_delete), app);

    GtkAccelGroup *accelerators = gtk_accel_group_new();
    gtk_window_add_accel_group(GTK_WINDOW(app->window), accelerators);
    add_accelerator(GTK_WINDOW(app->window), accelerators, new_button, GDK_KEY_n, GDK_CONTROL_MASK);
    add_accelerator(GTK_WINDOW(app->window), accelerators, open_button, GDK_KEY_o, GDK_CONTROL_MASK);
    add_accelerator(GTK_WINDOW(app->window), accelerators, save_button, GDK_KEY_s, GDK_CONTROL_MASK);
    add_accelerator(GTK_WINDOW(app->window), accelerators, save_as_button, GDK_KEY_s,
                    (GdkModifierType)(GDK_CONTROL_MASK | GDK_SHIFT_MASK));
    add_accelerator(GTK_WINDOW(app->window), accelerators, find_button, GDK_KEY_f, GDK_CONTROL_MASK);
    add_accelerator(GTK_WINDOW(app->window), accelerators, goto_button, GDK_KEY_l, GDK_CONTROL_MASK);
    add_accelerator(GTK_WINDOW(app->window), accelerators, check_button, GDK_KEY_F5, 0);
    g_object_unref(accelerators);

    output_set(app,
        "Rook is ready.\n\n"
        "F5 runs the Luau compiler when 'luau-compile' is available on PATH.\n"
        "Without it, Rook runs a lightweight structural check instead.\n"
        "Press Ctrl+Space for word completion from the current file.");
    new_document(app, NULL, NULL);
    gtk_widget_show_all(app->window);
    gtk_revealer_set_reveal_child(GTK_REVEALER(app->search_revealer), FALSE);
    update_status(app);
}
