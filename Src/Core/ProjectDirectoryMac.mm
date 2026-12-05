#import <Foundation/Foundation.h>

#include <filesystem>

namespace cn {

std::filesystem::path userDocumentsDirectory() {
    @autoreleasepool {
        NSURL* directory = [[NSFileManager defaultManager]
            URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
        const char* path = directory.fileSystemRepresentation;
        return path ? std::filesystem::path(path) : std::filesystem::path{};
    }
}

}
