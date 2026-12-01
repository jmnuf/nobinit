// TODO: Do we really need curl? I think we can make do without it.
// Just used it for ease of getting this done sooner since I don't remember network code
#include <curl/curl.h>

#define NOB_IMPLEMENTATION
#define NOB_STRIP_PREFIX
#include "nob.h"

#include "templates.c"

#ifndef _WIN32
#include <pwd.h>
#endif

#if _WIN32
#  ifdef __GNUC__
#    define DEFAULT_COMPILER "cc"
#  elif defined(__clang__)
#    define DEFAULT_COMPILER "clang"
#  elif defined(_MSC_VER)
#    define DEFAULT_COMPILER "cl.exe"
#  endif
#else
#  define DEFAULT_COMPILER "cc"
#endif //  _WIN32

#define zstr_eq(a, b) (strcmp(a, b) == 0)

#define NOBINIT_DIRNAME ".nobinit"

typedef struct {
  const char *bootstrapper;
  const char *base_path;
  const char *name;
  bool run;
  bool local;

  const Template_Data *template_data;
} Project_Setup;

Project_Setup setup = {0};

Cmd cmd = {0};

void usage(const char *program) {
  printf("Usage: %s [FLAGS] <name>\n", program);
  printf("    name                    ---        Name of the folder/project to initialize\n");
  printf("    FLAGS:\n");
  printf("        -c <compiler-name>  ---        Bootstrap nob with the specified compiler\n");
  printf("                                       Default compiler is '"DEFAULT_COMPILER"'\n");
  printf("        -local              ---        Don't do network request and use cached local nob.h version\n");
  printf("        -t <template-name>  ---        Specify project template to use. Defaults to 'simple'\n");
  printf("        -h                  ---        Print this help message\n");
  printf("    Templates:\n");
  for (size_t i = 0; i < templates_count; ++i) {
    printf("        %s\n", templates[i]->name);
  }
}

bool sb_reserve(String_Builder *sb, size_t req_cap) {
  if (sb->capacity < req_cap) {
    size_t ncap = sb->capacity == 0 ? NOB_DA_INIT_CAP : sb->capacity;
    while (ncap < req_cap) ncap = ncap * 2;
    char *nptr = realloc(sb->items, ncap*sizeof(char));
    if (!nptr) return false;
    sb->items = nptr;
    sb->capacity = ncap;
  }
  return true;
}

#ifdef _WIN32
const char *win32_get_env(const char *name) {
  char c = 0;
  size_t n = GetEnvironmentVariable(name, &c, 0);
  if (n == 0) return NULL;
  char *buf = (char*)malloc(n);
  if (!buf) return NULL;
  GetEnvironmentVariable(name, buf, n);
  return buf;
}
#endif

const char *get_home_path() {
  const char *home_path = NULL;
#ifdef _WIN32
  const char *wdrive = win32_get_env("HOMEDRIVE");
  const char *wpath = win32_get_env("HOMEPATH");
  if (wdrive && wpath) {
    home_path = temp_sprintf("%s%s", wdrive, wpath);
  }
  if (wdrive) free(wdrive);
  if (wpath) free(wpath);
#else
  home_path = getenv("HOME");
  if (home_path == NULL) {
    struct passwd *pwd = getpwuid(getuid());
    if (pwd) home_path = pwd->pw_dir;
  }
  if (home_path) home_path = temp_strdup(home_path);
#endif // WIN32

  if (!home_path) {
    nob_log(ERROR, "Failed to get home directory");
  }

  return home_path;
}

bool sv_includes(const String_View sv, const char *substr) {
  size_t substr_len = strlen(substr);
  if (substr_len > sv.count) return false;

  for (size_t i = 0; i <= sv.count - substr_len; ++i) {
    bool found = true;
    for (size_t j = 0; j < substr_len; ++j) {
      char a = sv.data[i+j];
      char b = substr[j];
      if (a != b) {
        found = false;
        break;
      }
    }
    if (found) return true;
  }

  return false;
}

static size_t _curl_mem_callback(void *contents, size_t size, size_t nmemb, void *pUser) {
  String_Builder *sb = (String_Builder*)pUser;
  size_t real_size = size * nmemb;

  if (!sb_reserve(sb, sb->count + real_size + 1)) return 0;

  memcpy(sb->items + sb->count, contents, real_size);
  sb->count += real_size;
  sb->items[sb->count] = 0;

  return real_size;
}

bool fetch_latest_nob_h() {
  bool result = true;
  size_t save_point = temp_save();
  String_Builder sb = {0};

  curl_global_init(CURL_GLOBAL_ALL);
  CURL *handle = NULL;

  const char *home_path = get_home_path();
  const char *nobinitdir = temp_sprintf("%s/"NOBINIT_DIRNAME, home_path);
  if (!mkdir_if_not_exists(nobinitdir)) return_defer(false);

  handle = curl_easy_init();
  if (!handle) return_defer(false);

  curl_easy_setopt(handle, CURLOPT_URL, "https://raw.githubusercontent.com/tsoding/nob.h/refs/heads/main/nob.h");
  curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, _curl_mem_callback);
  curl_easy_setopt(handle, CURLOPT_WRITEDATA, &sb);

  nob_log(INFO, "curl <raw.githubusercontent.com/tsoding/nob.h>");
  CURLcode ret = curl_easy_perform(handle);
  if (ret != CURLE_OK) {
    nob_log(NOB_ERROR, "Curl failed: %s\n", curl_easy_strerror(ret));
    return_defer(false);
  }

  if (!write_entire_file(temp_sprintf("%s/nob.h", nobinitdir), sb.items, sb.count)) return_defer(false);
  nob_log(NOB_INFO, "Saved ~/"NOBINIT_DIRNAME"/nob.h");

defer:
  if (handle) curl_easy_cleanup(handle);
  curl_global_cleanup();

  if (sb.items) free(sb.items);
  temp_rewind(save_point);
  return result;
}

bool fetch_cached_nob_h() {
  const char *base_path = setup.base_path;
  bool result = true;
  size_t save_point = temp_save();
  String_Builder sb = {0};

  const char *home = get_home_path();
  if (home == NULL) return_defer(false);

  const char *nobinitdir = temp_sprintf("%s/"NOBINIT_DIRNAME, home);
  if (!mkdir_if_not_exists(nobinitdir)) return_defer(false);

  const char *cached_nob_path = temp_sprintf("%s/nob.h", nobinitdir);
  if (!file_exists(cached_nob_path)) {
    nob_log(ERROR, "No cached nob.h exists in %s", cached_nob_path);
    return_defer(false);
  }
  if (!read_entire_file(cached_nob_path, &sb)) return_defer(false);

  const char *target_path = temp_sprintf("%s/nob.h", base_path);
  if (!write_entire_file(target_path, sb.items, sb.count)) return_defer(false);
  nob_log(NOB_INFO, "Created %s/nob.h", base_path);

defer:
  if (sb.items) free(sb.items);

  temp_rewind(save_point);

  return result;
}


bool create_template_files() {
  const Template_Data *tdata = setup.template_data;
  size_t file_count = 0, total_file_count = 0;
  size_t save_point = temp_save();
  for (const Template_File_Data *const*it = tdata->files; *it != NULL; ++it) {
    total_file_count++;
    temp_rewind(save_point);
    const Template_File_Data *fdata = *it;

    const char *file_path = temp_sprintf("%s/%s", setup.base_path, fdata->file_name);

    if (file_exists(file_path)) {
      nob_log(WARNING, "Skipping file %s because it already exists", file_path);
      continue;
    }

    if (!fdata->is_template) {
      if (!write_entire_file(file_path, fdata->data, fdata->data_length)) return false;
      file_count++;
      continue;
    }

    FILE *f = fopen(file_path, "w");
    if (!f) {
      nob_log(ERROR, "Failed to create file(%s): %s", file_path, strerror(errno));
      return false;
    }

    const char *project_name_template = "{{ project_name }}";
    size_t project_name_template_len = strlen(project_name_template);
    size_t data_len = fdata->data_length;
    for (size_t i = 0; i < data_len; ++i) {
      const char c = fdata->data[i];
      if (c != '{') {
        fputc(c, f);
        continue;
      }
      if (i + project_name_template_len > fdata->data_length) {
        fputc(c, f);
        continue;
      }
      if (memcmp((char*)(fdata->data + i), project_name_template, project_name_template_len) != 0) {
        fputc(c, f);
        continue;
      }

      fputs(setup.name, f);
      i += project_name_template_len - 1;
    }
    fclose(f);
    nob_log(INFO, "Created %s", file_path);

    file_count++;
  }
  nob_log(INFO, "Created %zu/%zu files from %s template", file_count, total_file_count, tdata->name);
  return true;
}

bool create_nob_h() {
  // If curl fails still check for local copy
  if (!setup.local) fetch_latest_nob_h();
  if (!fetch_cached_nob_h()) return false;
  return true;
}

void bootstrap_nob() {
  // Don't ask why I'm not doing this before. We can do that at a later date
  if (chdir(setup.base_path) != 0) {
    nob_log(ERROR, "Couldn't step into project dir: %s", strerror(errno));
    nob_log(INFO, "Bootstrapping was stopped because of error");
    return;
  }
  cmd_append(&cmd, setup.bootstrapper);
  if (zstr_eq(setup.bootstrapper, "cl.exe")) {
    cmd_append(&cmd, "/Fe:nob.exe");
  } else {
    cmd_append(&cmd, "-o", "nob");
  }
  cmd_append(&cmd, "nob.c");
  if (!cmd_run(&cmd)) {
    nob_log(INFO, "Failed to bootstrap nob");
  } else {
    nob_log(INFO, "nob has been bootstrapped succesfully");
  }
}

int main(int argc, char **argv) {
  const char *program_name = shift(argv, argc);
  String_View name_sv = {0};
  bool bootstrap = false;

  while (argc > 0) {
    const char *arg = shift(argv, argc);

    if (zstr_eq(arg, "-h") || zstr_eq(arg, "--help")) {
      usage(program_name);
      return 0;
    }

    if (zstr_eq(arg, "-cc")) {
      bootstrap = true;
      setup.bootstrapper = "cc";
      continue;
    }

    if (zstr_eq(arg, "-c")) {
      if (argc == 0) {
        nob_log(ERROR, "Missing to provide a compiler name for bootstrapping after '-c' flag");
        usage(program_name);
        return 1;
      }

      bootstrap = true;
      const char *compiler_name = shift(argv, argc);
      if (zstr_eq(compiler_name, "msvc")) {
        setup.bootstrapper = "cl.exe";
      } else {
        setup.bootstrapper = compiler_name;
      }
      continue;
    }

    if (zstr_eq(arg, "-local")) {
      setup.local = true;
      continue;
    }

    if (zstr_eq(arg, "-t")) {
      if (argc == 0) {
        nob_log(ERROR, "Missing to provide the template to use after '%s' flag", arg);
        usage(program_name);
        return 1;
      }
      const char *tn = shift(argv, argc);
      const Template_Data *selected = NULL;
      for (size_t i = 0; i < templates_count; ++i) {
        if (zstr_eq(tn, templates[i]->name)) {
          selected = templates[i];
          break;
        }
      }
      if (!selected) {
        nob_log(ERROR, "Unknown template provided after '%s' flag: '%s'", arg, tn);
        usage(program_name);
        return 1;
      }
      setup.template_data = selected;
      continue;
    }

    if (arg[0] == '-') {
      nob_log(ERROR, "Unknown flag provided: %s", arg);
      usage(program_name);
      return 1;
    }

    if (name_sv.data == NULL) {
      name_sv = sv_from_cstr(arg);
      setup.name = arg;
      continue;
    }

    nob_log(ERROR, "Unknown argument provided for project (%s): %s", setup.name, arg);
    usage(program_name);
    return 1;
  }

  if (name_sv.data == NULL) {
    nob_log(ERROR, "No project name was provided!");
    usage(program_name);
    return 1;
  }

  while (sv_end_with(name_sv, "/") || sv_end_with(name_sv, "\\")) {
    name_sv.count--;
  }

  if (name_sv.count == 0) {
    nob_log(ERROR, "Invalid project name provided");
    usage(program_name);
    return 1;
  }

  if (sv_eq(name_sv, sv_from_cstr("."))) {
    const char *cwd = get_current_dir_temp();
    if (cwd == NULL) return 1;
    setup.base_path = ".";
    setup.name = nob_path_name(cwd);
  } else {
    const char *path = temp_sv_to_cstr(name_sv);
    if (!mkdir_if_not_exists(path)) return 1;
    setup.base_path = path;
    if (sv_includes(name_sv, "/") || sv_includes(name_sv, "\\")) {
      setup.name = nob_path_name(path);
    } else {
      setup.name = path;
    }
  }

  if (!setup.template_data) {
    setup.template_data = &template_data_simple;
  }

  if (setup.bootstrapper) {
    cmd_append(&cmd, setup.bootstrapper);
  } else {
    nob_cc(&cmd);
  }
  setup.bootstrapper = cmd.items[0];
  cmd.count = 0;

  printf("==================================================\n");
  printf("ProjectSetup:\n");
  printf("    name: %s\n", setup.name);
  printf("    template: %s\n", setup.template_data->name);
  printf("    base_path: %s\n", setup.base_path);
  printf("    compiler: %s\n", setup.bootstrapper);
  printf("    local_nob: %s\n", setup.local ? "true" : "false");
  printf("--------------------------------------------------\n");

  if (!create_template_files()) return 1;

  if (!create_nob_h()) return 1;

  if (bootstrap) bootstrap_nob();

  return 0;
}

