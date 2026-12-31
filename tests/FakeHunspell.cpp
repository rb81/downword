// Stands in for libhunspell in the spelling test: a word is right when the
// .dic file lists it, in lower case. It suggests every word that starts with
// the same letter.

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {
struct Words
{
    std::vector<std::string> list;
};
std::string lower(std::string word)
{
    for (char &c : word)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return word;
}
} // namespace

extern "C" {

__attribute__((visibility("default"))) void *Hunspell_create(const char *, const char *dic)
{
    auto *words = new Words;
    std::ifstream file(dic);
    for (std::string line; std::getline(file, line);)
        words->list.push_back(line);
    return words;
}

__attribute__((visibility("default"))) void Hunspell_destroy(void *handle)
{
    delete static_cast<Words *>(handle);
}

__attribute__((visibility("default"))) int Hunspell_spell(void *handle, const char *word)
{
    for (const std::string &known : static_cast<Words *>(handle)->list)
        if (known == lower(word))
            return 1;
    return 0;
}

__attribute__((visibility("default"))) char *Hunspell_get_dic_encoding(void *)
{
    static char name[] = "UTF-8";
    return name;
}

__attribute__((visibility("default"))) int Hunspell_suggest(void *handle, char ***out, const char *word)
{
    std::vector<std::string> found;
    for (const std::string &known : static_cast<Words *>(handle)->list)
        if (!known.empty() && known[0] == lower(word)[0])
            found.push_back(known);
    *out = static_cast<char **>(std::malloc(sizeof(char *) * (found.size() + 1)));
    for (std::size_t i = 0; i < found.size(); ++i)
        (*out)[i] = strdup(found[i].c_str());
    return int(found.size());
}

__attribute__((visibility("default"))) void Hunspell_free_list(void *, char ***list, int count)
{
    for (int i = 0; i < count; ++i)
        std::free((*list)[i]);
    std::free(*list);
    *list = nullptr;
}

}
