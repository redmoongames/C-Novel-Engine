#import <Foundation/Foundation.h>

#include "Core/ProjectDirectory.hpp"

namespace cn {

std::filesystem::path userDocumentsDirectory() {
    @autoreleasepool {
        NSURL* directory = [[NSFileManager defaultManager]
            URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
        const char* path = directory.fileSystemRepresentation;
        return path ? std::filesystem::path(path) : std::filesystem::path{};
    }
}

std::vector<std::filesystem::path> appKitRecentProjects() {
    @autoreleasepool {
        std::vector<std::filesystem::path> paths;
        NSDictionary* saved=[[NSUserDefaults standardUserDefaults] persistentDomainForName:@"com.cnovels.studio"];
        id values=saved[@"recent-projects"];
        if (![values isKindOfClass:NSArray.class]) return paths;
        for (id value in static_cast<NSArray*>(values)) {
            if (![value isKindOfClass:NSString.class]) continue;
            const auto* path=[static_cast<NSString*>(value) fileSystemRepresentation];
            if (path && *path) paths.emplace_back(path);
        }
        return paths;
    }
}

}
