

#include "allocator.hpp"
#include <iostream>
#include <string>
#include <vector>

int main() {
    std::size_t poolSize;
    std::cin >> poolSize;
    
    // Create the allocator with the specified pool size
    TLSFAllocator allocator(poolSize);
    
    std::string command;
    while (std::cin >> command) {
        if (command == "ALLOC") {
            std::size_t size;
            std::cin >> size;
            void* ptr = allocator.allocate(size);
            if (ptr) {
                // Output the offset from the start of the memory pool
                std::cout << static_cast<char*>(ptr) - static_cast<char*>(allocator.getMemoryPoolStart()) << std::endl;
            } else {
                std::cout << "-1" << std::endl;
            }
        } else if (command == "FREE") {
            std::size_t offset;
            std::cin >> offset;
            if (offset == static_cast<std::size_t>(-1)) {
                // Special case for freeing nullptr
                allocator.deallocate(nullptr);
            } else {
                // Convert offset back to pointer
                void* ptr = static_cast<char*>(allocator.getMemoryPoolStart()) + offset;
                allocator.deallocate(ptr);
            }
        } else if (command == "MAX") {
            std::size_t maxSize = allocator.getMaxAvailableBlockSize();
            std::cout << maxSize << std::endl;
        }
    }
    
    return 0;
}

