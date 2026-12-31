#include "mrvLanguages.h"
#include "mrvFile.h"
#include "mrvHome.h"
#include "mrvMainWindow.h"

#include "mrvOS/mrvI8N.h"
#include "mrvOS/mrvRoot.h"
#include "mrvOS/mrvOS.h"

#include <FL/fl_ask.H>
#include <FL/filename.H>
#include <FL/fl_utf8.h>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Flex.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Multiline_Input.H>
#include <FL/Fl_Output.H>
#include <FL/Fl_Preferences.H>
#include <FL/Fl_Tabs.H>

#if defined(_WIN32)
#  include <windows.h>
#  include <winreg.h>
#else // Linux/Unix
#  include <unistd.h>
#  include <sys/types.h>
#  include <pwd.h>
#endif

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <filesystem>
namespace fs = std::filesystem;
#include <fstream>
#include <sstream>
#include <string>
#include <iostream>

std::string get_machine_id() {
    std::string out;


#if defined(_WIN32)
    //
    // Due to legacy issues, on AMD64 we relied on wmic for the license.
    //
    std::string errors;
    try
    {
        mrv::os::exec_command("powershell \"Get-CimInstance -ClassName Win32_ComputerSystemProduct | Select-Object -ExpandProperty UUID\"", out, errors);
    }
    catch(const std::exception& e)
    {
        std::cout << out << std::endl;
        std::cerr << errors << std::endl;
    }
#elif defined(__APPLE__)
    std::array<char, 128> buffer;
    std::unique_ptr<FILE, decltype(&pclose)> pipe(popen(
                                                      "ioreg -rd1 -c IOPlatformExpertDevice | grep IOPlatformUUID | cut -d '\"' -f4", "r"), pclose);
    if (pipe) {
        while (fgets(buffer.data(), buffer.size(), pipe.get()) != nullptr) {
            out += buffer.data();
        }
    }
#else
    std::ifstream f("/etc/machine-id");
    std::getline(f, out);
#endif
    out.erase(remove(out.begin(), out.end(), '\n'), out.end());
    out.erase(remove(out.begin(), out.end(), '\r'), out.end());
    out.erase(remove(out.begin(), out.end(), ' '), out.end());
    return out;
}


std::string licensepath()
{
    std::string out;
    const char* c = fl_getenv("MRV2_LICENSEPATH");
    if (!c || strlen(c) == 0)
    {
        out = mrv::homepath();
        out += "/.filmaura/";
    }
    else
    {
        out = c;
    }
    return out;
}

static void donate_cb(Fl_Widget* b, void* data)
{
    fl_alert("%s", _("Check your browser for a valid donation.  Send your machine id in the comment."));

    fl_open_uri("https://www.paypal.com/donate/?hosted_button_id=PSYEULZG24QHY");
    fl_alert("%s", _("If you submitted a valid donation, you will get a message in the mail activating your license plan."));
}

static void exit_cb(Fl_Widget* b, void* data)
{
    exit(1);
}

Fl_Multiline_Input* master_key;

static void install_cb(Fl_Widget* b, void* data)
{
    std::string key = master_key->value();
    if (key.empty())
    {
        fl_alert("%s", _("Please fill in the master key with the one you got."));
        return;
    }

    std::string prefs_file = licensepath() + "/mrv2_licenses.lic";

    std::ofstream s(prefs_file);
    s << key << std::endl;

    fl_alert("Saved master key file to %s\n\nMove it some place safe and set the environment variable MRV2_LICENSEPATH pointing to it on each machine.", prefs_file.c_str());

    exit(0);
}


int main(int argc, char** argv)
{
    mrv::set_root_path(argc, argv);

    std::string msg = mrv::setLanguageLocale();
    std::cout << msg << std::endl;

    const std::string machine_id = get_machine_id();

    MainWindow win(640, 560, _("License helper"));
    win.begin();

    Fl_Tabs*    tabs = new Fl_Tabs(20, 30, 600, win.h()-30);
    tabs->labelsize(20);
    tabs->selection_color(FL_CYAN);

    { // Node-locked license
        Fl_Flex* node_locked = new Fl_Flex(20, 60, 600, tabs->h() - 40,
                                           _("Node-Locked License"));
        node_locked->margin(10, 15, 10, 15);
        node_locked->gap(10);

        Fl_Box* intro = new Fl_Box(0, 0, 0, 0);
        intro->label(_("To unlock features, please submit the machine id below with your Paypal donation of:"));
        intro->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        node_locked->fixed(intro, 40);

        // One table: price, plan and features, row by row.  All three
        // columns have the same number of lines, so the rows line up.
        Fl_Flex* table = new Fl_Flex(0, 0, 0, 0);
        table->type(Fl_Flex::HORIZONTAL);
        table->box(FL_ENGRAVED_BOX);
        table->margin(15, 5, 10, 5);
        table->gap(10);

        Fl_Box* usd = new Fl_Box(0, 0, 0, 0);
        usd->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        usd->labelfont(FL_HELVETICA_BOLD);
        usd->label(R"TEXT(USD $ 25
USD $ 50
USD $ 75
USD $150
USD $300)TEXT");

        Fl_Box* plan_type = new Fl_Box(0, 0, 0, 0);
        plan_type->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        plan_type->labelfont(FL_HELVETICA_BOLD);
        plan_type->label(R"TEXT(Solo
Standard
Edit
Pro
Pro+)TEXT");

        Fl_Box* plan_features = new Fl_Box(0, 0, 0, 0);
        plan_features->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        const char* features = _(R"TEXT(
Color Area Tools for one year
Solo + Full Python access for one year
Standard + Editing for one year
Editing + Voice and Link Annotations for one year
All of Pro but without expiration date (you own it).
)TEXT");
        // Skip the leading newline here, to keep existing translations valid.
        if (*features == '\n') ++features;
        plan_features->label(features);

        table->fixed(usd, 85);
        table->fixed(plan_type, 75);
        table->end();
        node_locked->fixed(table, 110);

        Fl_Box* listed = new Fl_Box(0, 0, 0, 0);
        listed->label(_("Only the listed amounts unlock features; all others are regular donations."));
        listed->labelfont(FL_HELVETICA_ITALIC);
        listed->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        node_locked->fixed(listed, 35);

        Fl_Box* internet = new Fl_Box(0, 0, 0, 0);
        internet->label(_("Your email will be added to mrv2's Internet database.\n"
                          "You need an Internet connection to use."));
        internet->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        node_locked->fixed(internet, 45);

        Fl_Box* machine_label = new Fl_Box(0, 0, 0, 0, _("Machine ID"));
        machine_label->labelfont(FL_HELVETICA_BOLD);
        machine_label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        node_locked->fixed(machine_label, 20);

        Fl_Flex* id_row = new Fl_Flex(0, 0, 0, 0);
        id_row->type(Fl_Flex::HORIZONTAL);
        id_row->gap(10);

        // Static, as the Copy button's callback reads it.
        static Fl_Output* machine;
        machine = new Fl_Output(0, 0, 0, 0);
        machine->value(machine_id.c_str());

        Fl_Button* copy = new Fl_Button(0, 0, 0, 0, _("Copy"));
        copy->callback([](Fl_Widget*, void*)
            {
                const char* id = machine->value();
                Fl::copy(id, static_cast<int>(strlen(id)), 1);
            });

        id_row->fixed(copy, 90);
        id_row->end();
        node_locked->fixed(id_row, 35);

        Fl_Flex* buttons = new Fl_Flex(0, 0, 0, 0);
        buttons->type(Fl_Flex::HORIZONTAL);
        new Fl_Box(0, 0, 0, 0); // left spacer
        Fl_Button* donate = new Fl_Button(0, 0, 0, 0, _("Donate"));
        donate->color(FL_CYAN);
        donate->labelfont(FL_HELVETICA_BOLD);
        donate->callback(donate_cb, nullptr);
        new Fl_Box(0, 0, 0, 0); // right spacer
        buttons->fixed(donate, 220);
        buttons->end();
        node_locked->fixed(buttons, 40);

        new Fl_Box(0, 0, 0, 0); // takes up the leftover space
        node_locked->end();
    }

    {
        Fl_Group* floating = new Fl_Group(20, 60, 600-20, tabs->h() - 40,
                                          "Floating Licenses");

        Fl_Box*    box = new Fl_Box(20, 60, 580, 160);
        box->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
        box->label(_("Floating licenses available upon request. Contact\n"
                     "ggarra13@@gmail.com and once agreed upon price,\n"
                     "you will be given a Master Key.  Enter it here and\n"
                     "follow the instructions you will be given."));

        master_key = new Fl_Multiline_Input(20, 220, 580, 200, _("Master Key"));
        master_key->align(FL_ALIGN_CENTER | FL_ALIGN_TOP);

        Fl_Button* install = new Fl_Button(340, 480, 250, 40, _("Install"));
        install->callback((Fl_Callback*)install_cb, nullptr);

        Fl_Button* demo = new Fl_Button(80, 480, 220, 40, _("Demo"));
        demo->callback((Fl_Callback*)exit_cb, nullptr);

        floating->end();
    }

    {

        Fl_Flex* custom_dev = new Fl_Flex(20, 60, 600, tabs->h() - 30,
                                           _("Custom Development"));
        custom_dev->box(FL_ENGRAVED_BOX);
        Fl_Flex* custom_msg = new Fl_Flex(20, 60, 600, 400);

        Fl_Box*  intro = new Fl_Box(20, 0, 600, 40);
        intro->labelfont(FL_HELVETICA);
        intro->label(_(R"TEXT(For custom development:)TEXT"));
        intro->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);

        Fl_Box*    prices = new Fl_Box(20, 0, 600, 360);
        prices->box(FL_ENGRAVED_BOX);
        prices->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
        prices->label(_(R"TEXT(Contact ggarra13@@gmail.com)TEXT"));


        custom_msg->gap(20);
        custom_msg->fixed(intro, intro->h());
        custom_msg->fixed(prices, prices->h());
        custom_msg->end();

        custom_dev->margin(10, 10, 10, 10);
        custom_dev->gap(5);
        custom_dev->fixed(custom_msg, custom_msg->h());
        custom_dev->end();
    }

    tabs->end();

    win.callback((Fl_Callback*)exit_cb, nullptr);



    win.end();
    win.show();
    win.always_on_top();
    return Fl::run();
}

#if defined(_WIN32) && defined(_MSC_VER)

#include <stdio.h>

#include <FL/fl_utf8.h>
#include <FL/fl_string_functions.h>

int WINAPI WinMain(
    HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    int rc;
    int i;
    int argc;
    char** argv;

    /*
     * If we are compiling in debug mode, open a console window so
     * we can see any printf's, etc...
     *
     * While we can detect if the program was run from the command-line -
     * look at the CMDLINE environment variable, it will be "WIN" for
     * programs started from the GUI - the shell seems to run all Windows
     * applications in the background anyways...
     */

    /* Convert the command line arguments to UTF-8 */
    LPWSTR* wideArgv = CommandLineToArgvW(GetCommandLineW(), &argc);

    /* Allocate an array of 'argc + 1' string pointers */
    argv = (char **)malloc((argc + 1) * sizeof(char *));

    /* Convert the command line arguments to UTF-8 */
    for (i = 0; i < argc; i++) {
        /* find the required size of the buffer */
        int u8size = WideCharToMultiByte(CP_UTF8,     /* CodePage */
                                         0,           /* dwFlags */
                                         wideArgv[i], /* lpWideCharStr */
                                         -1,          /* cchWideChar */
                                         NULL,        /* lpMultiByteStr */
                                         0,           /* cbMultiByte */
                                         NULL,        /* lpDefaultChar */
                                         NULL);       /* lpUsedDefaultChar */
        if (u8size > 0) {
            char *strbuf = (char *)malloc(u8size);
            int ret = WideCharToMultiByte(CP_UTF8,     /* CodePage */
                                          0,           /* dwFlags */
                                          wideArgv[i], /* lpWideCharStr */
                                          -1,          /* cchWideChar */
                                          strbuf,      /* lpMultiByteStr */
                                          u8size,      /* cbMultiByte */
                                          NULL,        /* lpDefaultChar */
                                          NULL);       /* lpUsedDefaultChar */
            if (ret) {
                argv[i] = strbuf;
            } else {
                argv[i] = _strdup("");
                free(strbuf);
                fprintf(stderr, "Failed to convert arg %d\n", i);
            }
        } else {
            argv[i] = _strdup("");
        }
    }
    argv[argc] = NULL; /* required by C standard at end of list */

    /* Free the wide character string array */
    LocalFree(wideArgv);

    /* Call the program's entry point main() */
    rc = main(argc, argv);

    /* Cleanup allocated memory for argv */
    for (int i = 0; i < argc; ++i)
    {
        free((void*)argv[i]);
    }
    free((void*)argv);

    return rc;
}

#endif
