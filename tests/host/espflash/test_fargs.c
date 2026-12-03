/* flasher_args.json: a real idf.py output, other shapes, and everything that must be refused. */
#include <string.h>
#include "fargs.h"
#include "t.h"

#define P(s) fargs_parse((s), strlen(s), &f)

static const char *IDF_OUTPUT =
    "{\n"
    "    \"write_flash_args\" : [ \"--flash_mode\", \"dio\",\n"
    "                           \"--flash_size\", \"2MB\",\n"
    "                           \"--flash_freq\", \"80m\" ],\n"
    "    \"flash_settings\" : {\n"
    "        \"flash_mode\": \"dio\",\n"
    "        \"flash_size\": \"2MB\",\n"
    "        \"flash_freq\": \"80m\"\n"
    "    },\n"
    "    \"flash_files\" : {\n"
    "        \"0x10000\" : \"hello_world.bin\",\n"
    "        \"0x0\" : \"bootloader/bootloader.bin\",\n"
    "        \"0x8000\" : \"partition_table/partition-table.bin\"\n"
    "    },\n"
    "    \"bootloader\" : { \"offset\" : \"0x0\", \"file\" : \"bootloader/bootloader.bin\", \"encrypted\" : \"false\" },\n"
    "    \"partition-table\" : { \"offset\" : \"0x8000\", \"file\" : \"partition_table/partition-table.bin\", \"encrypted\" : \"false\" },\n"
    "    \"app\" : { \"offset\" : \"0x10000\", \"file\" : \"hello_world.bin\", \"encrypted\" : \"false\" },\n"
    "    \"extra_esptool_args\" : {\n"
    "        \"after\"  : \"hard_reset\",\n"
    "        \"before\" : \"default_reset\",\n"
    "        \"stub\"   : true,\n"
    "        \"chip\"   : \"esp32s3\"\n"
    "    }\n"
    "}\n";

int main(void)
{
    fargs_t f;

    CHECK(P(IDF_OUTPUT) == FARGS_OK);
    CHECK(!strcmp(f.chip, "esp32s3") && !strcmp(f.mode, "dio") && !strcmp(f.freq, "80m") && !strcmp(f.size, "2MB"));
    CHECK(f.nfiles == 3);
    CHECK(f.files[0].offset == 0x0 && !strcmp(f.files[0].path, "bootloader/bootloader.bin"));      /* sorted by offset */
    CHECK(f.files[1].offset == 0x8000 && !strcmp(f.files[1].path, "partition_table/partition-table.bin"));
    CHECK(f.files[2].offset == 0x10000 && !strcmp(f.files[2].path, "hello_world.bin"));

    /* no chip, no settings: still fine */
    CHECK(P("{\"flash_files\": {\"0x10000\": \"app.bin\"}}") == FARGS_OK);
    CHECK(f.nfiles == 1 && f.chip[0] == 0 && f.mode[0] == 0 && f.freq[0] == 0 && f.size[0] == 0);
    /* decimal offsets, escapes, backslashes from a Windows build, whitespace everywhere */
    CHECK(P(" { \"flash_files\" : { \"65536\" : \"sub\\\\dir\\/a\\u0062.bin\" } , \"x\" : [1, 2.5e3, null, {\"a\": []}] } ") == FARGS_OK);
    CHECK(f.files[0].offset == 65536 && !strcmp(f.files[0].path, "sub/dir/ab.bin"));
    /* keys may come in any order, unknown members of any type are skipped */
    CHECK(P("{\"extra_esptool_args\":{\"chip\":\"esp32\",\"n\":-1.5},\"junk\":\"}{\",\"flash_files\":{\"0x1000\":\"b.bin\",\"0x10000\":\"a.bin\"},"
            "\"flash_settings\":{\"flash_mode\":null,\"flash_freq\":\"40m\"}}") == FARGS_OK);
    CHECK(!strcmp(f.chip, "esp32") && f.mode[0] == 0 && !strcmp(f.freq, "40m") && f.nfiles == 2 && f.files[0].offset == 0x1000);
    /* a chip written in the other style is passed on as written; imgrules decides what it means */
    CHECK(P("{\"flash_files\":{\"0x0\":\"a.bin\"},\"extra_esptool_args\":{\"chip\":\"esp32-c3\"}}") == FARGS_OK && !strcmp(f.chip, "esp32-c3"));

    /* errors */
    CHECK(P("") == FARGS_SYNTAX);
    CHECK(P("not json") == FARGS_SYNTAX);
    CHECK(P("[]") == FARGS_SYNTAX);
    CHECK(P("{\"flash_files\": {\"0x0\": \"a.bin\"}") == FARGS_SYNTAX);                  /* missing brace */
    CHECK(P("{\"flash_files\": {\"0x0\": \"a.bin\"}} extra") == FARGS_SYNTAX);
    CHECK(P("{\"flash_files\": {\"0x0\": \"a.bin\",}}") == FARGS_SYNTAX);                /* trailing comma */
    CHECK(P("{\"flash_files\": {\"0x0\": \"a.bin\"\n") == FARGS_SYNTAX);
    CHECK(P("{\"flash_files\": {\"0x0\": \"unterminated}}") == FARGS_SYNTAX);
    CHECK(P("{\"a\": \"bad \\q escape\"}") == FARGS_SYNTAX);
    CHECK(P("{\"a\": \"\\u12\"}") == FARGS_SYNTAX);
    CHECK(P("{}") == FARGS_NO_FILES);
    CHECK(P("{\"flash_files\": {}}") == FARGS_NO_FILES);
    CHECK(P("{\"flash_files\": []}") == FARGS_NO_FILES);                                 /* wrong type: not the object we want */
    CHECK(P("{\"flash_files\": {\"banana\": \"a.bin\"}}") == FARGS_BAD_OFFSET);
    CHECK(P("{\"flash_files\": {\"\": \"a.bin\"}}") == FARGS_BAD_OFFSET);
    CHECK(P("{\"flash_files\": {\"0x0\": \"a.bin\", \"0\": \"b.bin\"}}") == FARGS_DUP_OFFSET);
    CHECK(P("{\"flash_files\": {\"0x0\": 5}}") == FARGS_BAD_PATH);
    CHECK(P("{\"flash_files\": {\"0x0\": \"\"}}") == FARGS_BAD_PATH);
    CHECK(P("{\"flash_files\": {\"0x0\": \"../../etc/x.bin\"}}") == FARGS_BAD_PATH);
    CHECK(P("{\"flash_files\": {\"0x0\": \"a/../../x.bin\"}}") == FARGS_BAD_PATH);
    CHECK(P("{\"flash_files\": {\"0x0\": \"/sdcard/x.bin\"}}") == FARGS_BAD_PATH);
    CHECK(P("{\"flash_files\": {\"0x0\": \"C:\\\\x.bin\"}}") == FARGS_BAD_PATH);
    CHECK(P("{\"flash_files\": {\"0x0\": \"a//b.bin\"}}") == FARGS_BAD_PATH);
    CHECK(P("{\"flash_files\": {\"0x0\": \"./a.bin\"}}") == FARGS_BAD_PATH);

    char big[4096];
    strcpy(big, "{\"flash_files\": {\"0x0\": \"");
    memset(big + strlen(big), 'x', 200);
    strcpy(big + strlen(big), ".bin\"}}");
    CHECK(P(big) == FARGS_BAD_PATH);                                                     /* longer than a path may be */

    /* the file limit */
    char many[2048] = "{\"flash_files\": {";
    for (int i = 0; i < FARGS_MAX_FILES + 1; i++) {
        char e[48];
        snprintf(e, sizeof(e), "%s\"0x%x\": \"f%d.bin\"", i ? "," : "", (unsigned)i * 0x1000, i);
        strcat(many, e);
    }
    strcat(many, "}}");
    CHECK(P(many) == FARGS_TOO_MANY);
    many[strlen(many) - strlen(",\"0x10000\": \"f16.bin\"}}")] = 0;
    strcat(many, "}}");
    CHECK(P(many) == FARGS_OK && f.nfiles == FARGS_MAX_FILES);

    /* depth bomb and size limit */
    char deep[512];
    memset(deep, '[', 200);
    deep[200] = 0;
    char doc[600];
    snprintf(doc, sizeof(doc), "{\"x\": %s}", deep);
    CHECK(P(doc) == FARGS_SYNTAX);
    CHECK(fargs_parse("{}", 0, &f) == FARGS_SYNTAX);
    CHECK(fargs_parse(NULL, 5, &f) == FARGS_SYNTAX);
    CHECK(fargs_parse("{}", FARGS_MAX_JSON + 1, &f) == FARGS_SYNTAX);

    /* not NUL terminated: the length is what counts */
    const char raw[] = "{\"flash_files\":{\"0x0\":\"a.bin\"}}JUNKJUNK";
    CHECK(fargs_parse(raw, strlen(raw) - 8, &f) == FARGS_OK);
    CHECK(fargs_parse(raw, strlen(raw), &f) == FARGS_SYNTAX);

    CHECK(fargs_path_ok("a.bin") && fargs_path_ok("a/b/c.bin") && !fargs_path_ok("..") && !fargs_path_ok("a/.") && !fargs_path_ok(NULL));
    for (int e = 0; e <= FARGS_TOO_MANY; e++) {
        CHECK(strlen(fargs_err_text((fargs_err_t)e)) > 1);
    }
    DONE("test_fargs");
}
