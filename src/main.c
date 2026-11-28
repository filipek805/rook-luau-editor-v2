#include "editor.h"
#include <gtksourceview/gtksource.h>

int main(int argc, char **argv)
{
    gtk_source_init();

    GtkApplication *application = gtk_application_new(
        "dev.rook.luau-editor", G_APPLICATION_DEFAULT_FLAGS);

    g_signal_connect(application, "activate",
                     G_CALLBACK(rook_editor_activate), NULL);

    int status = g_application_run(G_APPLICATION(application), argc, argv);
    g_object_unref(application);
    gtk_source_finalize();
    return status;
}
