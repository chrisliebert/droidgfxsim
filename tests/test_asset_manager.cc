#include "test_helpers.h"
#include "common/asset_manager.hpp"
#include <cstring>

int runAssetManagerTests() {
    int failures = 0;

    AssetManager mgr;

    // Test 1: Load data.xml
    {
        std::string xml = mgr.loadTextFile("data.xml");
        if (xml.empty()) {
            std::cerr << "AssetManagerTest: Failed to load data.xml" << std::endl;
            failures++;
        }
        if (xml.find("<WavefrontFile") == std::string::npos) {
            std::cerr << "AssetManagerTest: data.xml content invalid" << std::endl;
            failures++;
        }

        char* xmlChars = mgr.loadTextChars("data.xml");
        if (!xmlChars) {
            std::cerr << "AssetManagerTest: loadTextChars failed for data.xml" << std::endl;
            failures++;
        } else {
            if (std::strstr(xmlChars, "<WavefrontFile") == nullptr) {
                std::cerr << "AssetManagerTest: loadTextChars data.xml content invalid" << std::endl;
                failures++;
            }
            delete[] xmlChars;
        }
    }

    // Test 2: Non-existent file error handling
    {
        std::string missing = mgr.loadTextFile("non_existent_file_xyz.txt");
        if (!missing.empty()) {
            std::cerr << "AssetManagerTest: Non-existent file should return empty string" << std::endl;
            failures++;
        }
        char* missingChars = mgr.loadTextChars("non_existent_file_xyz.txt");
        if (missingChars != nullptr) {
            std::cerr << "AssetManagerTest: Non-existent file loadTextChars should return nullptr" << std::endl;
            delete[] missingChars;
            failures++;
        }
        size_t missingLen = 99;
        unsigned char* missingBin = mgr.loadBinaryFile("non_existent_file_xyz.bin", missingLen);
        if (missingBin != nullptr || missingLen != 0) {
            std::cerr << "AssetManagerTest: Non-existent binary file should return nullptr and len=0" << std::endl;
            delete[] missingBin;
            failures++;
        }
    }

    // Test 3: Load binary file
    {
        size_t len = 0;
        unsigned char* data = mgr.loadBinaryFile("debug.png", len);
        if (!data || len == 0) {
            std::cerr << "AssetManagerTest: Failed to load debug.png" << std::endl;
            failures++;
        } else {
            // PNG signature check (0x89 'P' 'N' 'G')
            if (data[0] != 0x89 || data[1] != 'P' || data[2] != 'N' || data[3] != 'G') {
                std::cerr << "AssetManagerTest: debug.png header invalid" << std::endl;
                failures++;
            }
            delete [] data;
        }
    }

    // Test 4: Path traversal & unsafe path rejection
    {
        ASSERT_TRUE(AssetManager::isSafeAssetPath("data.xml"));
        ASSERT_TRUE(AssetManager::isSafeAssetPath("textures/debug.png"));

        const char* unsafePaths[] = {
            "../data.xml",
            "foo/../../data.xml",
            "..\\data.xml",
            "/etc/passwd",
            "C:\\Windows\\win.ini",
            "",
            nullptr
        };

        for (const char* unsafePath : unsafePaths) {
            const char* label = unsafePath ? unsafePath : "(nullptr)";
            if (AssetManager::isSafeAssetPath(unsafePath)) {
                std::cerr << "AssetManagerTest: isSafeAssetPath accepted unsafe path: " << label << std::endl;
                failures++;
            }

            std::string text = mgr.loadTextFile(unsafePath);
            if (!text.empty()) {
                std::cerr << "AssetManagerTest: loadTextFile accepted unsafe path: " << label << std::endl;
                failures++;
            }

            char* chars = mgr.loadTextChars(unsafePath);
            if (chars != nullptr) {
                std::cerr << "AssetManagerTest: loadTextChars accepted unsafe path: " << label << std::endl;
                delete[] chars;
                failures++;
            }

            size_t len = 12345;
            unsigned char* bin = mgr.loadBinaryFile(unsafePath, len);
            if (bin != nullptr || len != 0) {
                std::cerr << "AssetManagerTest: loadBinaryFile accepted unsafe path or left len!=0: " << label << std::endl;
                delete[] bin;
                failures++;
            }
        }
    }

    return failures;
}
