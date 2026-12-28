#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

int main()
{
    if (mkdir("/data/dir", 0755) != 0)
    {
        return 1;
    }

    {
        std::ofstream out("/data/dir/file.txt", std::ios::binary);
        if (!out)
        {
            return 2;
        }

        out << "hello VFS";
        out.close();

        if (!out)
        {
            return 3;
        }
    }

    {
        std::ifstream in("/data/dir/file.txt", std::ios::binary);
        if (!in)
        {
            return 4;
        }

        in.seekg(6);

        std::string text;
        in >> text;

        if (text != "VFS")
        {
            return 5;
        }
    }

    FILE* file = std::fopen("/data/dir/file.txt", "ab");
    if (!file)
    {
        return 6;
    }

    if (std::fwrite("!", 1, 1, file) != 1 || std::fclose(file) != 0)
    {
        return 7;
    }

    struct stat info{};
    if (stat("/data/dir/file.txt", &info) != 0 || info.st_size != 10)
    {
        return 8;
    }

    if (std::rename("/data/dir/file.txt", "/data/dir/renamed.txt") != 0)
    {
        return 9;
    }

    DIR* dir = opendir("/data/dir");
    if (!dir)
    {
        return 10;
    }

    bool seen = false;
    while (auto* entry = readdir(dir))
    {
        if (std::strcmp(entry->d_name, "renamed.txt") == 0)
        {
            seen = true;
        }
    }

    if (closedir(dir) != 0 || !seen)
    {
        return 11;
    }

    if (unlink("/data/dir/renamed.txt") != 0 || rmdir("/data/dir") != 0)
    {
        return 12;
    }

    {
        std::ifstream asset("/assets/seed.txt");
        std::string   text;

        asset >> text;

        if (text != "seed")
        {
            return 13;
        }

        FILE* forbidden = std::fopen("/assets/seed.txt", "wb");
        if (forbidden)
        {
            std::fclose(forbidden);
            return 14;
        }
    }

    return 0;
}
