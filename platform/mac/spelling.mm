#import <AppKit/AppKit.h>
#include "spelling.h"

namespace msime::mac
{
std::vector<std::string> EnglishSpellingSuggestions(const std::string &word, std::size_t limit)
{
    std::vector<std::string> result;
    if (word.empty() || !limit || ![NSThread isMainThread])
        return result;
    @autoreleasepool
    {
        NSString *text = [NSString stringWithUTF8String:word.c_str()];
        if (!text)
            return result;
        NSArray<NSString *> *guesses = [[NSSpellChecker sharedSpellChecker]
            guessesForWordRange:NSMakeRange(0, text.length) inString:text language:@"en_US" inSpellDocumentWithTag:0];
        for (NSString *guess in guesses)
        {
            const char *value = guess.UTF8String;
            if (!value || !*value)
                continue;
            std::string suggestion(value);
            if (suggestion.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos)
                continue;
            result.push_back(std::move(suggestion));
            if (result.size() == limit)
                break;
        }
    }
    return result;
}
}
