// Writes down how it was called and answers as yt-dlp does for "http://host/watch?v=<file>".
#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    std::string page, me = argv[0];
    if (FILE* f = fopen((me + ".log").c_str(), "a")) {
        for (int i = 1; i < argc; ++i) fprintf(f, "%s\n", argv[i]);
        fclose(f);
    }
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]).rfind("http", 0) == 0) page = argv[i];
    const size_t at = page.find("/watch?v=");
    if (at == std::string::npos || page.find("private") != std::string::npos) {
        fprintf(stderr, "ERROR: [generic] Unable to download webpage: Video unavailable. This video is private\n");
        return 1;
    }
    printf("{\"id\":\"1\",\"title\":\"A clip from a page\",\"extractor\":\"generic\",\"extractor_key\":\"Generic\",\"ext\":\"mkv\","
           "\"protocol\":\"http\",\"duration\":20,\"webpage_url\":\"%s\",\"url\":\"%s/%s\",\"format_id\":\"0\",\"http_headers\":{}}\n",
           page.c_str(), page.substr(0, at).c_str(), page.substr(at + 9).c_str());
    return 0;
}
