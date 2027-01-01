#include <cstdio>
#include <fstream>
#include <string>
#include <sys/stat.h>

int main()
{
    {
        std::ofstream out("created.txt", std::ios::binary);
        if (!out)
        {
            return 1;
        }

        out << "native guest";
        out.close();

        if (!out)
        {
            return 2;
        }
    }

    {
        std::ifstream in(":accounts/meta.xml");
        std::string   contents;
        if (!(in >> contents) || contents != "accounts")
        {
            return 3;
        }
    }

    struct stat info{};
    if (stat(":accounts/meta.xml", &info) != 0 || info.st_size != 8 || info.st_mtime == 0)
    {
        return 4;
    }

    if (auto* file = std::fopen(":accounts/meta.xml", "wb"))
    {
        std::fclose(file);
        return 5;
    }

    return 0;
}
