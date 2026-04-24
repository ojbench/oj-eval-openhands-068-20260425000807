

#include "allocator.hpp"
#include <cstdlib>  // For malloc and free
#include <cstring>
#include <cassert>
#include <climits>
#include <algorithm> // For std::min

// Helper function to calculate floor of log2
static int floor_log2(std::size_t size) {
    if (size == 0) return -1;
    return 63 - __builtin_clzll(size);
}

TLSFAllocator::TLSFAllocator(std::size_t memoryPoolSize) : poolSize(memoryPoolSize) {
    // Allocate memory pool
    memoryPool = std::malloc(poolSize);
    if (!memoryPool) {
        throw std::bad_alloc();
    }
    
    // Initialize the index structure
    index.fliBitmap = 0;
    for (int i = 0; i < FLI_SIZE; ++i) {
        index.sliBitmaps[i] = 0;
        for (int j = 0; j < SLI_SIZE; ++j) {
            index.freeLists[i][j] = nullptr;
        }
    }
    
    // Initialize the memory pool
    initializeMemoryPool(poolSize);
}

TLSFAllocator::~TLSFAllocator() {
    if (memoryPool) {
        std::free(memoryPool);
        memoryPool = nullptr;
    }
}

void* TLSFAllocator::getMemoryPoolStart() const {
    return memoryPool;
}

std::size_t TLSFAllocator::getMemoryPoolSize() const {
    return poolSize;
}

std::size_t TLSFAllocator::getMaxAvailableBlockSize() const {
    // Find the largest block size that has free blocks
    if (index.fliBitmap == 0) {
        return 0;
    }
    
    // Find the highest set bit in fliBitmap
    int fli = 31 - __builtin_clz(index.fliBitmap);
    
    // Find the highest set bit in sliBitmaps[fli]
    int sli = 15 - __builtin_clz(index.sliBitmaps[fli]);
    
    // Calculate the minimum size for this FLI/SLI combination
    std::size_t minSize = (1ULL << fli);
    std::size_t fliSize = (1ULL << fli);
    std::size_t divisions = std::min(fliSize, static_cast<std::size_t>(16));
    std::size_t blockSize = minSize + (sli * (minSize / divisions));
    
    return blockSize;
}

void TLSFAllocator::initializeMemoryPool(std::size_t size) {
    // Create a single free block that covers the entire memory pool
    BlockHeader* header = static_cast<BlockHeader*>(memoryPool);
    header->data = static_cast<char*>(memoryPool) + sizeof(BlockHeader);
    header->size = size;
    header->isFree = true;
    header->prevPhysBlock = nullptr;
    header->nextPhysBlock = nullptr;
    
    // Initialize the free block
    FreeBlock* freeBlock = static_cast<FreeBlock*>(header);
    freeBlock->prevFree = nullptr;
    freeBlock->nextFree = nullptr;
    
    // Insert the free block into the index
    insertFreeBlock(freeBlock);
}

void* TLSFAllocator::allocate(std::size_t size) {
    if (size == 0) {
        return nullptr;
    }
    
    // Add space for the header
    std::size_t totalSize = size + sizeof(BlockHeader);
    
    // Find a suitable block
    FreeBlock* block = findSuitableBlock(totalSize);
    if (!block) {
        return nullptr; // No suitable block found
    }
    
    // Remove the block from the free list
    removeFreeBlock(block);
    
    // Split the block if it's too large
    if (block->size > totalSize + sizeof(BlockHeader) + 16) { // Minimum block size after split
        splitBlock(block, totalSize);
    }
    
    // Mark the block as allocated
    block->isFree = false;
    
    // Return pointer to the data portion
    return block->data;
}

void TLSFAllocator::deallocate(void* ptr) {
    if (!ptr) {
        return;
    }
    
    // Get the block header from the data pointer
    BlockHeader* header = reinterpret_cast<BlockHeader*>(
        reinterpret_cast<char*>(ptr) - sizeof(BlockHeader)
    );
    
    // Mark the block as free
    header->isFree = true;
    
    // Cast to FreeBlock for insertion into free lists
    FreeBlock* freeBlock = reinterpret_cast<FreeBlock*>(header);
    
    // Merge with adjacent free blocks
    mergeAdjacentFreeBlocks(freeBlock);
    
    // Insert the (possibly merged) block back into the free lists
    insertFreeBlock(freeBlock);
}

void TLSFAllocator::splitBlock(FreeBlock* block, std::size_t size) {
    // Calculate the size of the remaining block
    std::size_t remainingSize = block->size - size;
    
    // Create a new block header for the remaining space
    BlockHeader* newHeader = reinterpret_cast<BlockHeader*>(
        reinterpret_cast<char*>(block) + size
    );
    
    // Set up the new block
    newHeader->data = reinterpret_cast<char*>(newHeader) + sizeof(BlockHeader);
    newHeader->size = remainingSize;
    newHeader->isFree = true;
    newHeader->prevPhysBlock = block;
    newHeader->nextPhysBlock = block->nextPhysBlock;
    
    // Update the original block
    block->size = size;
    
    // Update physical block links
    if (block->nextPhysBlock) {
        block->nextPhysBlock->prevPhysBlock = newHeader;
    }
    block->nextPhysBlock = newHeader;
    
    // Initialize the new free block
    FreeBlock* newFreeBlock = reinterpret_cast<FreeBlock*>(newHeader);
    newFreeBlock->prevFree = nullptr;
    newFreeBlock->nextFree = nullptr;
    
    // Insert the new free block into the free lists
    insertFreeBlock(newFreeBlock);
}

TLSFAllocator::FreeBlock* TLSFAllocator::findSuitableBlock(std::size_t size) {
    // Find the appropriate FLI and SLI for the requested size
    int fli, sli;
    mappingFunction(size, fli, sli);
    
    // First, try to find a block in the exact FLI/SLI
    if (fli < FLI_SIZE && sli < SLI_SIZE && 
        (index.fliBitmap & (1U << fli)) && 
        (index.sliBitmaps[fli] & (1U << sli))) {
        
        FreeBlock* block = index.freeLists[fli][sli];
        if (block) {
            return block;
        }
    }
    
    // If no block found, search in higher FLI levels
    for (int i = fli + 1; i < FLI_SIZE; ++i) {
        if (index.fliBitmap & (1U << i)) {
            // Find the first set bit in the SLI bitmap
            int j = __builtin_ctz(index.sliBitmaps[i]);
            return index.freeLists[i][j];
        }
    }
    
    // No suitable block found
    return nullptr;
}

void TLSFAllocator::mergeAdjacentFreeBlocks(FreeBlock* block) {
    // Check if the next physical block is free and merge if so
    if (block->nextPhysBlock && block->nextPhysBlock->isFree) {
        FreeBlock* nextBlock = static_cast<FreeBlock*>(block->nextPhysBlock);
        
        // Remove the next block from the free list
        removeFreeBlock(nextBlock);
        
        // Merge the blocks
        block->size += nextBlock->size;
        block->nextPhysBlock = nextBlock->nextPhysBlock;
        
        // Update the next physical block's prevPhysBlock pointer
        if (nextBlock->nextPhysBlock) {
            nextBlock->nextPhysBlock->prevPhysBlock = block;
        }
    }
    
    // Check if the previous physical block is free and merge if so
    if (block->prevPhysBlock && block->prevPhysBlock->isFree) {
        FreeBlock* prevBlock = static_cast<FreeBlock*>(block->prevPhysBlock);
        
        // Remove the previous block from the free list
        removeFreeBlock(prevBlock);
        
        // Merge the blocks
        prevBlock->size += block->size;
        prevBlock->nextPhysBlock = block->nextPhysBlock;
        
        // Update the next physical block's prevPhysBlock pointer
        if (block->nextPhysBlock) {
            block->nextPhysBlock->prevPhysBlock = prevBlock;
        }
        
        // Use the previous block as the merged block
        block = prevBlock;
    }
}

void TLSFAllocator::insertFreeBlock(FreeBlock* block) {
    // Calculate FLI and SLI for the block
    int fli, sli;
    mappingFunction(block->size, fli, sli);
    
    // Ensure indices are within bounds
    fli = std::min(fli, FLI_SIZE - 1);
    sli = std::min(sli, SLI_SIZE - 1);
    
    // Insert at the beginning of the list
    FreeBlock* head = index.freeLists[fli][sli];
    block->nextFree = head;
    block->prevFree = nullptr;
    
    if (head) {
        head->prevFree = block;
    }
    
    index.freeLists[fli][sli] = block;
    
    // Update bitmaps
    index.fliBitmap |= (1U << fli);
    index.sliBitmaps[fli] |= (1U << sli);
}

void TLSFAllocator::removeFreeBlock(FreeBlock* block) {
    // Calculate FLI and SLI for the block
    int fli, sli;
    mappingFunction(block->size, fli, sli);
    
    // Ensure indices are within bounds
    fli = std::min(fli, FLI_SIZE - 1);
    sli = std::min(sli, SLI_SIZE - 1);
    
    // Remove from the list
    if (block->prevFree) {
        block->prevFree->nextFree = block->nextFree;
    } else {
        // This block is the head of the list
        index.freeLists[fli][sli] = block->nextFree;
    }
    
    if (block->nextFree) {
        block->nextFree->prevFree = block->prevFree;
    }
    
    // Update bitmaps
    if (!index.freeLists[fli][sli]) {
        index.sliBitmaps[fli] &= ~(1U << sli);
        if (!index.sliBitmaps[fli]) {
            index.fliBitmap &= ~(1U << fli);
        }
    }
}

void TLSFAllocator::mappingFunction(std::size_t size, int& fli, int& sli) {
    // Calculate FLI: floor(log2(size))
    if (size < 2) {
        fli = 0;
    } else {
        fli = floor_log2(size);
    }
    
    // Ensure FLI is within bounds
    fli = std::min(fli, FLI_SIZE - 1);
    
    // Calculate the number of divisions for this FLI level
    std::size_t divisions = std::min(static_cast<std::size_t>(1 << fli), static_cast<std::size_t>(16));
    
    // Calculate the minimum size for this FLI level
    std::size_t minSize = (1ULL << fli);
    
    // Calculate SLI: which subdivision within the FLI level
    if (divisions == 0) {
        sli = 0;
    } else {
        sli = static_cast<int>(((size - minSize) * divisions) / minSize);
    }
    
    // Ensure SLI is within bounds
    sli = std::min(sli, SLI_SIZE - 1);
}

