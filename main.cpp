#include "raylib.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {
constexpr int kBoxX = 5;
constexpr int kBoxY = 5;
constexpr int kBoxZ = 5;
constexpr int kCellCount = kBoxX * kBoxY * kBoxZ;
constexpr int kPieceTypeCount = 2;
constexpr int kPieceTypeA = 0;
constexpr int kPieceTypeB = 1;

constexpr int ClampWordBits(int totalBits, int offset) {
  const int remaining = totalBits - offset;
  if (remaining <= 0) return 0;
  return remaining >= 64 ? 64 : remaining;
}

constexpr uint64_t LowerBitMask(int bitCount) {
  if (bitCount <= 0) return 0ULL;
  if (bitCount >= 64) return ~0ULL;
  return (1ULL << bitCount) - 1ULL;
}

constexpr int kBitsW0 = ClampWordBits(kCellCount, 0);
constexpr int kBitsW1 = ClampWordBits(kCellCount, 64);
constexpr int kBitsW2 = ClampWordBits(kCellCount, 128);
constexpr uint64_t kValidMaskW0 = LowerBitMask(kBitsW0);
constexpr uint64_t kValidMaskW1 = LowerBitMask(kBitsW1);
constexpr uint64_t kValidMaskW2 = LowerBitMask(kBitsW2);

struct Int3 {
  int x;
  int y;
  int z;
};

struct Mask125 {
  uint64_t w0 = 0;
  uint64_t w1 = 0;
  uint64_t w2 = 0;

  bool operator==(const Mask125& other) const noexcept = default;
};

struct Placement {
  Mask125 mask;
  Int3 offset;
};

struct PieceType {
  std::string name;
  std::vector<Int3> voxels;
  std::vector<Placement> placements;
  std::vector<std::vector<int>> placementsByCell;
  int maxPlacementsPerCell = 0;
};

bool CompareInt3(const Int3& a, const Int3& b) {
  if (a.x != b.x) return a.x < b.x;
  if (a.y != b.y) return a.y < b.y;
  return a.z < b.z;
}

int ToIndex(int x, int y, int z) {
  return x + kBoxX * y + (kBoxX * kBoxY) * z;
}

void SetBit(Mask125& m, int idx) {
  if (idx < 64) {
    m.w0 |= (1ULL << idx);
  } else if (idx < 128) {
    m.w1 |= (1ULL << (idx - 64));
  } else {
    m.w2 |= (1ULL << (idx - 128));
  }
}

bool Overlaps(const Mask125& a, const Mask125& b) {
  return ((a.w0 & b.w0) != 0) || ((a.w1 & b.w1) != 0) || ((a.w2 & b.w2) != 0);
}

Mask125 OrMask(const Mask125& a, const Mask125& b) {
  return {a.w0 | b.w0, a.w1 | b.w1, a.w2 | b.w2};
}

bool IsBitSet(const Mask125& m, int idx) {
  if (idx < 64) return (m.w0 & (1ULL << idx)) != 0;
  if (idx < 128) return (m.w1 & (1ULL << (idx - 64))) != 0;
  return (m.w2 & (1ULL << (idx - 128))) != 0;
}

int PopCountMask(const Mask125& m) {
  return static_cast<int>(std::popcount(m.w0 & kValidMaskW0) + std::popcount(m.w1 & kValidMaskW1) +
                          std::popcount(m.w2 & kValidMaskW2));
}

std::string ShapeKey(const std::vector<Int3>& points) {
  std::string key;
  key.reserve(points.size() * 12);
  for (const Int3& p : points) {
    key += std::to_string(p.x);
    key += ",";
    key += std::to_string(p.y);
    key += ",";
    key += std::to_string(p.z);
    key += ";";
  }
  return key;
}

std::vector<std::array<int, 3>> GenerateAxisPermutations() {
  std::vector<std::array<int, 3>> perms;
  std::array<int, 3> p = {0, 1, 2};
  do {
    perms.push_back(p);
  } while (std::next_permutation(p.begin(), p.end()));
  return perms;
}

int PermutationSign(const std::array<int, 3>& p) {
  int inversions = 0;
  for (int i = 0; i < 3; ++i) {
    for (int j = i + 1; j < 3; ++j) {
      if (p[i] > p[j]) ++inversions;
    }
  }
  return (inversions % 2 == 0) ? 1 : -1;
}

Int3 ApplyRotation(const Int3& v, const std::array<int, 3>& perm, const std::array<int, 3>& sign) {
  const int src[3] = {v.x, v.y, v.z};
  return {sign[0] * src[perm[0]], sign[1] * src[perm[1]], sign[2] * src[perm[2]]};
}

std::vector<std::vector<Int3>> GenerateUniqueOrientations(const std::vector<Int3>& voxels) {
  std::vector<std::vector<Int3>> unique;
  std::vector<std::string> keys;
  const std::vector<std::array<int, 3>> perms = GenerateAxisPermutations();

  for (const std::array<int, 3>& perm : perms) {
    const int permSign = PermutationSign(perm);
    for (int sx : {-1, 1}) {
      for (int sy : {-1, 1}) {
        for (int sz : {-1, 1}) {
          if (permSign * sx * sy * sz != 1) continue;  // only proper rotations

          std::array<int, 3> sign = {sx, sy, sz};
          std::vector<Int3> oriented;
          oriented.reserve(voxels.size());
          for (const Int3& v : voxels) {
            oriented.push_back(ApplyRotation(v, perm, sign));
          }

          int minX = oriented[0].x;
          int minY = oriented[0].y;
          int minZ = oriented[0].z;
          for (const Int3& p : oriented) {
            minX = std::min(minX, p.x);
            minY = std::min(minY, p.y);
            minZ = std::min(minZ, p.z);
          }
          for (Int3& p : oriented) {
            p.x -= minX;
            p.y -= minY;
            p.z -= minZ;
          }

          std::sort(oriented.begin(), oriented.end(), CompareInt3);
          const std::string key = ShapeKey(oriented);
          if (std::find(keys.begin(), keys.end(), key) == keys.end()) {
            keys.push_back(key);
            unique.push_back(oriented);
          }
        }
      }
    }
  }

  return unique;
}

std::vector<Placement> GeneratePlacementsForBox(const std::vector<Int3>& pieceVoxels) {
  std::vector<Placement> placements;
  const std::vector<std::vector<Int3>> orientations = GenerateUniqueOrientations(pieceVoxels);

  for (const std::vector<Int3>& oriented : orientations) {
    int maxX = 0;
    int maxY = 0;
    int maxZ = 0;
    for (const Int3& p : oriented) {
      maxX = std::max(maxX, p.x);
      maxY = std::max(maxY, p.y);
      maxZ = std::max(maxZ, p.z);
    }

    const int spanX = maxX + 1;
    const int spanY = maxY + 1;
    const int spanZ = maxZ + 1;
    if (spanX > kBoxX || spanY > kBoxY || spanZ > kBoxZ) continue;

    for (int oz = 0; oz <= kBoxZ - spanZ; ++oz) {
      for (int oy = 0; oy <= kBoxY - spanY; ++oy) {
        for (int ox = 0; ox <= kBoxX - spanX; ++ox) {
          Mask125 mask{};
          for (const Int3& p : oriented) {
            const int idx = ToIndex(ox + p.x, oy + p.y, oz + p.z);
            SetBit(mask, idx);
          }
          placements.push_back({mask, {ox, oy, oz}});
        }
      }
    }
  }

  return placements;
}

int FindFirstFreeCell(const Mask125& boardMask) {
  const uint64_t freeW0 = (~boardMask.w0) & kValidMaskW0;
  if (freeW0 != 0ULL) return static_cast<int>(std::countr_zero(freeW0));

  const uint64_t freeW1 = (~boardMask.w1) & kValidMaskW1;
  if (freeW1 != 0ULL) return 64 + static_cast<int>(std::countr_zero(freeW1));

  const uint64_t freeW2 = (~boardMask.w2) & kValidMaskW2;
  if (freeW2 != 0ULL) return 128 + static_cast<int>(std::countr_zero(freeW2));

  return -1;
}

void ForEachSetCell(const Mask125& mask, const auto& onCell) {
  uint64_t bits0 = mask.w0 & kValidMaskW0;
  while (bits0 != 0ULL) {
    const int bit = static_cast<int>(std::countr_zero(bits0));
    onCell(bit);
    bits0 &= (bits0 - 1ULL);
  }

  uint64_t bits1 = mask.w1 & kValidMaskW1;
  while (bits1 != 0ULL) {
    const int bit = static_cast<int>(std::countr_zero(bits1));
    onCell(64 + bit);
    bits1 &= (bits1 - 1ULL);
  }

  uint64_t bits2 = mask.w2 & kValidMaskW2;
  while (bits2 != 0ULL) {
    const int bit = static_cast<int>(std::countr_zero(bits2));
    onCell(128 + bit);
    bits2 &= (bits2 - 1ULL);
  }
}

void BuildPlacementIndexByCell(PieceType& pieceType) {
  pieceType.placementsByCell.assign(kCellCount, {});
  for (int placementIndex = 0; placementIndex < static_cast<int>(pieceType.placements.size()); ++placementIndex) {
    ForEachSetCell(pieceType.placements[placementIndex].mask, [&](int cellIndex) {
      pieceType.placementsByCell[cellIndex].push_back(placementIndex);
    });
  }

  int maxList = 0;
  for (const auto& list : pieceType.placementsByCell) {
    maxList = std::max(maxList, static_cast<int>(list.size()));
  }
  pieceType.maxPlacementsPerCell = maxList;
}

struct SolverStateKey {
  Mask125 boardMask;
  std::array<uint8_t, kPieceTypeCount> remaining{};

  bool operator==(const SolverStateKey& other) const noexcept = default;
};

uint64_t SplitMix64(uint64_t x) {
  x += 0x9e3779b97f4a7c15ULL;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

struct SolverStateKeyHasher {
  size_t operator()(const SolverStateKey& key) const noexcept {
    uint64_t h = 0x6eed0e9da4d94a4fULL;
    h ^= SplitMix64(key.boardMask.w0 + 0x9e3779b97f4a7c15ULL);
    h ^= SplitMix64(key.boardMask.w1 + 0xbf58476d1ce4e5b9ULL);
    h ^= SplitMix64(key.boardMask.w2 + 0x94d049bb133111ebULL);
    const uint64_t remainingPacked =
        (static_cast<uint64_t>(key.remaining[kPieceTypeA]) << 32) |
        static_cast<uint64_t>(key.remaining[kPieceTypeB]);
    h ^= SplitMix64(remainingPacked);
    return static_cast<size_t>(h);
  }
};

struct SearchState {
  Mask125 boardMask{};
  std::array<uint8_t, kPieceTypeCount> remaining{};
  std::array<std::vector<int>, kPieceTypeCount> placementsByType;
  int placedCount = 0;
};

struct SolverScratch {
  std::vector<std::array<std::vector<int>, kPieceTypeCount>> candidatesPerDepth;

  SolverScratch(int maxDepth, const std::array<PieceType, kPieceTypeCount>& pieceTypes)
      : candidatesPerDepth(static_cast<size_t>(maxDepth) + 1U) {
    for (auto& perType : candidatesPerDepth) {
      for (int typeIndex = 0; typeIndex < kPieceTypeCount; ++typeIndex) {
        perType[typeIndex].reserve(static_cast<size_t>(pieceTypes[typeIndex].maxPlacementsPerCell));
      }
    }
  }
};

using DeadEndCache = std::unordered_set<SolverStateKey, SolverStateKeyHasher>;

bool IsSearchStopped(const std::atomic<bool>& externalStop, const std::atomic<bool>& localStop) {
  return externalStop.load(std::memory_order_relaxed) || localStop.load(std::memory_order_relaxed);
}

void CollectCandidatesForCell(const std::array<PieceType, kPieceTypeCount>& pieceTypes,
                              const SearchState& state,
                              int freeCell,
                              std::array<std::vector<int>, kPieceTypeCount>& candidateBuffers,
                              std::array<int, kPieceTypeCount>& candidateCounts) {
  for (int typeIndex = 0; typeIndex < kPieceTypeCount; ++typeIndex) {
    auto& candidates = candidateBuffers[typeIndex];
    candidates.clear();
    candidateCounts[typeIndex] = 0;
    if (state.remaining[typeIndex] == 0) continue;

    const auto& placementsByCell = pieceTypes[typeIndex].placementsByCell[freeCell];
    for (int placementIndex : placementsByCell) {
      if (!Overlaps(state.boardMask, pieceTypes[typeIndex].placements[placementIndex].mask)) {
        candidates.push_back(placementIndex);
      }
    }
    candidateCounts[typeIndex] = static_cast<int>(candidates.size());
  }
}

int ComputeRemainingVolume(const std::array<uint8_t, kPieceTypeCount>& remaining,
                          const std::array<int, kPieceTypeCount>& pieceTypeVolumes) {
  int volume = 0;
  for (int typeIndex = 0; typeIndex < kPieceTypeCount; ++typeIndex) {
    volume += static_cast<int>(remaining[typeIndex]) * pieceTypeVolumes[typeIndex];
  }
  return volume;
}

bool SolveFirstFitDfsByType(const std::array<PieceType, kPieceTypeCount>& pieceTypes,
                            int totalPieceCount,
                            int totalPieceVolume,
                            int emptyCellQuota,
                            const std::array<int, kPieceTypeCount>& pieceTypeVolumes,
                            SearchState& state,
                            std::atomic<uint64_t>& iterationCounter,
                            const std::atomic<bool>& stopRequested,
                            std::atomic<bool>& localStop,
                            SolverScratch& scratch,
                            DeadEndCache& deadEndCache,
                            int recursionDepth) {
  iterationCounter.fetch_add(1, std::memory_order_relaxed);
  if (IsSearchStopped(stopRequested, localStop)) return false;
  if (state.placedCount == totalPieceCount) return true;

  const SolverStateKey cacheKey{state.boardMask, state.remaining};
  if (deadEndCache.contains(cacheKey)) return false;

  const int remainingVolume = ComputeRemainingVolume(state.remaining, pieceTypeVolumes);
  const int occupiedCells = totalPieceVolume - remainingVolume;
  const int reservedCells = PopCountMask(state.boardMask);
  const int skippedCells = reservedCells - occupiedCells;
  const int freeCells = kCellCount - reservedCells;
  if (remainingVolume > freeCells || skippedCells > emptyCellQuota) {
    if (!IsSearchStopped(stopRequested, localStop)) deadEndCache.insert(cacheKey);
    return false;
  }

  const int freeCell = FindFirstFreeCell(state.boardMask);
  if (freeCell < 0) {
    deadEndCache.insert(cacheKey);
    return false;
  }

  auto& candidateBuffers = scratch.candidatesPerDepth[static_cast<size_t>(recursionDepth)];
  std::array<int, kPieceTypeCount> candidateCounts{};
  CollectCandidatesForCell(pieceTypes, state, freeCell, candidateBuffers, candidateCounts);

  std::array<int, kPieceTypeCount> typeOrder{};
  int typeOrderCount = 0;
  for (int typeIndex = 0; typeIndex < kPieceTypeCount; ++typeIndex) {
    if (candidateCounts[typeIndex] > 0) {
      typeOrder[typeOrderCount++] = typeIndex;
    }
  }
  if (typeOrderCount == 2 && candidateCounts[typeOrder[1]] < candidateCounts[typeOrder[0]]) {
    std::swap(typeOrder[0], typeOrder[1]);
  }

  for (int orderIndex = 0; orderIndex < typeOrderCount; ++orderIndex) {
    const int typeIndex = typeOrder[orderIndex];
    for (int placementIndex : candidateBuffers[typeIndex]) {
      if (IsSearchStopped(stopRequested, localStop)) return false;

      const Mask125 previousMask = state.boardMask;
      state.boardMask = OrMask(previousMask, pieceTypes[typeIndex].placements[placementIndex].mask);
      --state.remaining[typeIndex];
      state.placementsByType[typeIndex].push_back(placementIndex);
      ++state.placedCount;

      if (SolveFirstFitDfsByType(pieceTypes, totalPieceCount, totalPieceVolume, emptyCellQuota, pieceTypeVolumes,
                                 state, iterationCounter, stopRequested, localStop, scratch, deadEndCache,
                                 recursionDepth + 1)) {
        return true;
      }

      --state.placedCount;
      state.placementsByType[typeIndex].pop_back();
      ++state.remaining[typeIndex];
      state.boardMask = previousMask;
    }
  }

  if (skippedCells < emptyCellQuota) {
    const Mask125 previousMask = state.boardMask;
    SetBit(state.boardMask, freeCell);
    if (SolveFirstFitDfsByType(pieceTypes, totalPieceCount, totalPieceVolume, emptyCellQuota, pieceTypeVolumes, state,
                               iterationCounter, stopRequested, localStop, scratch, deadEndCache,
                               recursionDepth + 1)) {
      return true;
    }
    state.boardMask = previousMask;
  }

  if (!IsSearchStopped(stopRequested, localStop)) {
    deadEndCache.insert(cacheKey);
  }
  return false;
}

void BuildFrontierStates(const std::array<PieceType, kPieceTypeCount>& pieceTypes,
                         int targetDepth,
                         int currentDepth,
                         int totalPieceCount,
                         int totalPieceVolume,
                         int emptyCellQuota,
                         const std::array<int, kPieceTypeCount>& pieceTypeVolumes,
                         const SearchState& state,
                         std::vector<SearchState>& frontierOut) {
  if (currentDepth >= targetDepth || state.placedCount == totalPieceCount) {
    frontierOut.push_back(state);
    return;
  }

  const int remainingVolume = ComputeRemainingVolume(state.remaining, pieceTypeVolumes);
  const int occupiedCells = totalPieceVolume - remainingVolume;
  const int reservedCells = PopCountMask(state.boardMask);
  const int skippedCells = reservedCells - occupiedCells;
  const int freeCells = kCellCount - reservedCells;
  if (remainingVolume > freeCells || skippedCells > emptyCellQuota) return;

  const int freeCell = FindFirstFreeCell(state.boardMask);
  if (freeCell < 0) return;

  std::array<std::vector<int>, kPieceTypeCount> candidateBuffers;
  std::array<int, kPieceTypeCount> candidateCounts{};
  CollectCandidatesForCell(pieceTypes, state, freeCell, candidateBuffers, candidateCounts);

  std::array<int, kPieceTypeCount> typeOrder{};
  int typeOrderCount = 0;
  for (int typeIndex = 0; typeIndex < kPieceTypeCount; ++typeIndex) {
    if (candidateCounts[typeIndex] > 0) {
      typeOrder[typeOrderCount++] = typeIndex;
    }
  }
  if (typeOrderCount == 2 && candidateCounts[typeOrder[1]] < candidateCounts[typeOrder[0]]) {
    std::swap(typeOrder[0], typeOrder[1]);
  }

  for (int orderIndex = 0; orderIndex < typeOrderCount; ++orderIndex) {
    const int typeIndex = typeOrder[orderIndex];
    for (int placementIndex : candidateBuffers[typeIndex]) {
      SearchState nextState = state;
      nextState.boardMask = OrMask(state.boardMask, pieceTypes[typeIndex].placements[placementIndex].mask);
      --nextState.remaining[typeIndex];
      nextState.placementsByType[typeIndex].push_back(placementIndex);
      ++nextState.placedCount;
      BuildFrontierStates(pieceTypes, targetDepth, currentDepth + 1, totalPieceCount, totalPieceVolume, emptyCellQuota,
                          pieceTypeVolumes, nextState, frontierOut);
    }
  }

  if (skippedCells < emptyCellQuota) {
    SearchState nextState = state;
    SetBit(nextState.boardMask, freeCell);
    BuildFrontierStates(pieceTypes, targetDepth, currentDepth + 1, totalPieceCount, totalPieceVolume, emptyCellQuota,
                        pieceTypeVolumes, nextState, frontierOut);
  }
}

bool ExpandSolutionToPieceInstances(const SearchState& solvedState,
                                    const std::vector<int>& pieceIndexToType,
                                    std::vector<int>& selectedPlacementOut) {
  selectedPlacementOut.assign(pieceIndexToType.size(), -1);
  std::array<size_t, kPieceTypeCount> nextPlacementByType{};
  for (size_t pieceIndex = 0; pieceIndex < pieceIndexToType.size(); ++pieceIndex) {
    const int typeIndex = pieceIndexToType[pieceIndex];
    if (typeIndex < 0 || typeIndex >= kPieceTypeCount) return false;
    const size_t positionInType = nextPlacementByType[typeIndex];
    if (positionInType >= solvedState.placementsByType[typeIndex].size()) return false;
    selectedPlacementOut[pieceIndex] = solvedState.placementsByType[typeIndex][positionInType];
    nextPlacementByType[typeIndex] = positionInType + 1U;
  }
  return true;
}

bool SolveFirstFit(const std::array<PieceType, kPieceTypeCount>& pieceTypes,
                   const std::array<uint8_t, kPieceTypeCount>& pieceTypeCounts,
                   const std::vector<int>& pieceIndexToType,
                   std::vector<int>& selectedPlacement,
                   std::atomic<uint64_t>& iterationCounter,
                   const std::atomic<bool>& stopRequested) {
  selectedPlacement.assign(pieceIndexToType.size(), -1);

  const int totalPieceCount = static_cast<int>(pieceTypeCounts[kPieceTypeA] + pieceTypeCounts[kPieceTypeB]);
  std::array<int, kPieceTypeCount> pieceTypeVolumes{};
  int totalPieceVolume = 0;
  for (int typeIndex = 0; typeIndex < kPieceTypeCount; ++typeIndex) {
    pieceTypeVolumes[typeIndex] = static_cast<int>(pieceTypes[typeIndex].voxels.size());
    totalPieceVolume += static_cast<int>(pieceTypeCounts[typeIndex]) * pieceTypeVolumes[typeIndex];
  }
  const int emptyCellQuota = kCellCount - totalPieceVolume;
  if (emptyCellQuota < 0) return false;

  SearchState rootState;
  rootState.remaining = pieceTypeCounts;
  for (int typeIndex = 0; typeIndex < kPieceTypeCount; ++typeIndex) {
    rootState.placementsByType[typeIndex].reserve(pieceTypeCounts[typeIndex]);
  }

  if (totalPieceCount == 0) return true;

  constexpr int kParallelSplitDepth = 2;
  std::vector<SearchState> frontier;
  frontier.reserve(2048);
  BuildFrontierStates(pieceTypes, std::min(kParallelSplitDepth, kCellCount), 0, totalPieceCount, totalPieceVolume,
                      emptyCellQuota, pieceTypeVolumes, rootState, frontier);
  if (frontier.empty()) return false;

  std::mutex solvedStateMutex;
  SearchState solvedState;
  std::atomic<bool> localStop{false};
  std::atomic<size_t> nextFrontierIndex{0};

  const unsigned int hardwareThreads = std::max(1u, std::thread::hardware_concurrency());
  const size_t workerCount = std::min(frontier.size(), static_cast<size_t>(hardwareThreads));
  std::vector<std::thread> workers;
  workers.reserve(workerCount);

  auto workerLoop = [&]() {
    SolverScratch scratch(kCellCount, pieceTypes);
    DeadEndCache deadEndCache;
    deadEndCache.reserve(1U << 16U);

    while (!IsSearchStopped(stopRequested, localStop)) {
      const size_t frontierIndex = nextFrontierIndex.fetch_add(1, std::memory_order_relaxed);
      if (frontierIndex >= frontier.size()) break;

      SearchState state = frontier[frontierIndex];
      if (SolveFirstFitDfsByType(pieceTypes, totalPieceCount, totalPieceVolume, emptyCellQuota, pieceTypeVolumes,
                                 state, iterationCounter, stopRequested, localStop, scratch, deadEndCache, 0)) {
        const bool wasAlreadyStopped = localStop.exchange(true, std::memory_order_relaxed);
        if (!wasAlreadyStopped) {
          std::lock_guard<std::mutex> lock(solvedStateMutex);
          solvedState = std::move(state);
        }
        break;
      }
    }
  };

  for (size_t i = 0; i < workerCount; ++i) {
    workers.emplace_back(workerLoop);
  }
  for (auto& worker : workers) {
    if (worker.joinable()) worker.join();
  }

  if (!localStop.load(std::memory_order_relaxed)) return false;
  return ExpandSolutionToPieceInstances(solvedState, pieceIndexToType, selectedPlacement);
}

std::vector<Int3> BuildPieceA() {
  int sx = 2;
  int sy = 4;
  int sz = 1;
  std::vector<Int3> voxels;
  voxels.reserve(sx * sy * sz);
  for (int z = 0; z < sz; ++z) {
    for (int y = 0; y < sy; ++y) {
      for (int x = 0; x < sx; ++x) {
        voxels.push_back({x, y, z});
      }
    }
  }
  return voxels;
}

std::vector<Int3> BuildPieceB() {
  std::vector<Int3> voxels;

  auto addRectLayer = [&voxels](int y, int sx, int sz) {
    const int startX = (kBoxX - sx) / 2;
    const int startZ = (kBoxZ - sz) / 2;
    for (int z = 0; z < sz; ++z) {
      for (int x = 0; x < sx; ++x) {
        voxels.push_back({startX + x, y, startZ + z});
      }
    }
  };

  // Layer von unten nach oben: 2x2, 2x1, 2x1, 2x2
  addRectLayer(0, 2, 2);
  addRectLayer(1, 2, 1);
  addRectLayer(2, 2, 1);
  addRectLayer(3, 2, 2);

  return voxels;
}

void DrawPiecePreview(const PieceType& piece, const Vector3& base, Color colorFill, Color colorWire) {
  for (const Int3& p : piece.voxels) {
    Vector3 pos = {
        base.x + static_cast<float>(p.x),
        base.y + static_cast<float>(p.y),
        base.z + static_cast<float>(p.z)
    };
    DrawCube(pos, 1.0f, 1.0f, 1.0f, colorFill);
    DrawCubeWires(pos, 1.0f, 1.0f, 1.0f, colorWire);
  }
}

void DrawPlacementMask(const Mask125& mask, Color fill, Color wire) {
  for (int z = 0; z < kBoxZ; ++z) {
    for (int y = 0; y < kBoxY; ++y) {
      for (int x = 0; x < kBoxX; ++x) {
        const int idx = ToIndex(x, y, z);
        if (!IsBitSet(mask, idx)) continue;
        const Vector3 cellCenter = {
            static_cast<float>(x) - 2.0f,
            static_cast<float>(y) + 0.5f,
            static_cast<float>(z) - 2.0f};
        DrawCube(cellCenter, 1.0f, 1.0f, 1.0f, fill);
        DrawCubeWires(cellCenter, 1.0f, 1.0f, 1.0f, wire);
      }
    }
  }
}
}  // namespace

int main() {
  static_assert(kCellCount == 125, "Expected a 5x5x5 board.");

  const int screenWidth = 1920;
  const int screenHeight = 1200;
  InitWindow(screenWidth, screenHeight, "wood-puzzle-solver | 5x5x5 bitboard prototype");
  SetTargetFPS(60);

  std::array<PieceType, kPieceTypeCount> pieceTypes;
  pieceTypes[kPieceTypeA].name = "Piece A (2x4x1)";
  pieceTypes[kPieceTypeA].voxels = BuildPieceA();
  pieceTypes[kPieceTypeA].placements = GeneratePlacementsForBox(pieceTypes[kPieceTypeA].voxels);
  BuildPlacementIndexByCell(pieceTypes[kPieceTypeA]);

  pieceTypes[kPieceTypeB].name = "Piece B (2x2 / 2x1 / 2x1 / 2x2)";
  pieceTypes[kPieceTypeB].voxels = BuildPieceB();
  pieceTypes[kPieceTypeB].placements = GeneratePlacementsForBox(pieceTypes[kPieceTypeB].voxels);
  BuildPlacementIndexByCell(pieceTypes[kPieceTypeB]);

  const PieceType& pieceA = pieceTypes[kPieceTypeA];
  const PieceType& pieceB = pieceTypes[kPieceTypeB];

  std::vector<int> pieceIndexToType;
  pieceIndexToType.reserve(12);
  for (int i = 0; i < 6; ++i) pieceIndexToType.push_back(kPieceTypeA);
  for (int i = 0; i < 6; ++i) pieceIndexToType.push_back(kPieceTypeB);
  std::vector<bool> pieceVisible(pieceIndexToType.size(), true);
  const std::array<uint8_t, kPieceTypeCount> pieceTypeCounts = {6, 6};

  std::vector<int> selectedPlacement(pieceIndexToType.size(), -1);
  std::mutex selectedPlacementMutex;
  std::atomic<uint64_t> iterationCounter{0};
  std::atomic<bool> stopRequested{false};
  std::atomic<bool> solverDone{false};
  std::atomic<bool> hasSolution{false};
  std::atomic<long long> solveElapsedMs{0};

  const auto solveStart = std::chrono::steady_clock::now();
  std::thread solverThread([&]() {
    std::vector<int> localPlacement;
    const bool found =
        SolveFirstFit(pieceTypes, pieceTypeCounts, pieceIndexToType, localPlacement, iterationCounter, stopRequested);
    const auto solveEnd = std::chrono::steady_clock::now();
    const auto solveDurationMs = std::chrono::duration_cast<std::chrono::milliseconds>(solveEnd - solveStart).count();
    solveElapsedMs.store(solveDurationMs, std::memory_order_relaxed);

    if (found) {
      std::lock_guard<std::mutex> lock(selectedPlacementMutex);
      selectedPlacement = localPlacement;
    }

    hasSolution.store(found, std::memory_order_relaxed);
    solverDone.store(true, std::memory_order_relaxed);
  });

  Camera3D camera{};
  camera.position = {7.0f, 7.0f, 7.0f};
  camera.target = {0.0f, 2.5f, 0.0f};
  camera.up = {0.0f, 1.0f, 0.0f};
  camera.fovy = 45.0f;
  camera.projection = CAMERA_PERSPECTIVE;

  const Vector3 orbitTarget = {0.0f, 2.5f, 0.0f};
  float yaw = -2.35619449f;
  float pitch = 0.61547971f;
  float radius = 11.0f;

  const int pieceTogglePanelX = 20;
  const int pieceTogglePanelY = 290;
  const int pieceToggleRowHeight = 24;
  const int pieceToggleBoxSize = 16;

  while (!WindowShouldClose()) {
    const float zoomDelta = GetMouseWheelMove();
    if (zoomDelta != 0.0f) {
      radius -= zoomDelta * 0.6f;
      if (radius < 4.0f) radius = 4.0f;
      if (radius > 30.0f) radius = 30.0f;
    }

    if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
      const Vector2 mouseDelta = GetMouseDelta();
      const float sensitivity = 0.0035f;
      yaw -= mouseDelta.x * sensitivity;
      pitch -= mouseDelta.y * sensitivity;

      if (pitch > 1.45f) pitch = 1.45f;
      if (pitch < -1.45f) pitch = -1.45f;
    }

    camera.target = orbitTarget;
    camera.position = {
        orbitTarget.x + radius * cosf(pitch) * cosf(yaw),
        orbitTarget.y + radius * sinf(pitch),
        orbitTarget.z + radius * cosf(pitch) * sinf(yaw)};

    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
      const Vector2 mousePos = GetMousePosition();
      for (int i = 0; i < static_cast<int>(pieceVisible.size()); ++i) {
        const Rectangle toggleBox = {
            static_cast<float>(pieceTogglePanelX),
            static_cast<float>(pieceTogglePanelY + i * pieceToggleRowHeight),
            static_cast<float>(pieceToggleBoxSize),
            static_cast<float>(pieceToggleBoxSize)};
        if (CheckCollisionPointRec(mousePos, toggleBox)) {
          pieceVisible[i] = !pieceVisible[i];
          break;
        }
      }
    }

    std::vector<int> placementSnapshot;
    if (hasSolution.load(std::memory_order_relaxed)) {
      std::lock_guard<std::mutex> lock(selectedPlacementMutex);
      placementSnapshot = selectedPlacement;
    }

    const bool isDone = solverDone.load(std::memory_order_relaxed);
    const long long elapsedMs =
        isDone ? solveElapsedMs.load(std::memory_order_relaxed)
               : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - solveStart)
                     .count();
    const int solveHours = static_cast<int>(elapsedMs / 3600000);
    const int solveMinutes = static_cast<int>((elapsedMs / 60000) % 60);
    const int solveSeconds = static_cast<int>((elapsedMs / 1000) % 60);
    const int solveMilliseconds = static_cast<int>(elapsedMs % 1000);

    BeginDrawing();
    ClearBackground(RAYWHITE);

    BeginMode3D(camera);
    DrawGrid(20, 1.0f);

    const Vector3 boxCenter = {0.0f, 2.5f, 0.0f};

    const std::array<Color, 8> pieceColors = {
        ORANGE, GREEN, RED, GOLD, PINK, PURPLE, SKYBLUE, LIME};
    const std::array<Color, 8> pieceWireColors = {
        MAROON, DARKGREEN, DARKBROWN, BROWN, MAGENTA, DARKPURPLE, BLUE, DARKGREEN};
    if (hasSolution.load(std::memory_order_relaxed)) {
      for (int i = 0; i < static_cast<int>(pieceIndexToType.size()); ++i) {
        if (!pieceVisible[i]) continue;
        if (i >= static_cast<int>(placementSnapshot.size()) || placementSnapshot[i] < 0) continue;
        const int typeIndex = pieceIndexToType[i];
        const Placement& placement = pieceTypes[typeIndex].placements[placementSnapshot[i]];
        DrawPlacementMask(placement.mask, pieceColors[i % pieceColors.size()], pieceWireColors[i % pieceWireColors.size()]);
      }
    }

    // Transparent hull last, so it does not occlude pieces via depth writes.
    DrawCube(boxCenter, 5.0f, 5.0f, 5.0f, Fade(SKYBLUE, 0.07f));
    DrawCubeWires(boxCenter, 5.0f, 5.0f, 5.0f, BLUE);

    DrawPiecePreview(pieceA, {-8.0f, 0.5f, 0.0f}, ORANGE, MAROON);
    DrawPiecePreview(pieceB, {7.0f, 0.5f, 0.0f}, GREEN, DARKGREEN);

    EndMode3D();

    DrawText("Rechte Maustaste halten + Maus bewegen: Kamera drehen", 20, 20, 20, DARKGRAY);
    DrawText("Mausrad: Zoom", 20, 45, 20, DARKGRAY);
    DrawText(TextFormat("Piece A: %s", pieceA.name.c_str()), 20, 80, 20, DARKGRAY);
    DrawText(TextFormat("Voxels A: %i | Placements A: %i", static_cast<int>(pieceA.voxels.size()),
                        static_cast<int>(pieceA.placements.size())),
             20, 105, 20, DARKGRAY);
    DrawText(TextFormat("Piece B: %s", pieceB.name.c_str()), 20, 130, 20, DARKGRAY);
    DrawText(TextFormat("Voxels B: %i | Placements B: %i", static_cast<int>(pieceB.voxels.size()),
                        static_cast<int>(pieceB.placements.size())),
             20, 155, 20, DARKGRAY);
    const bool solutionFound = hasSolution.load(std::memory_order_relaxed);
    DrawText(TextFormat("Solver status: %s",
                        isDone ? (solutionFound ? "DONE (FOUND)" : "DONE (NO SOLUTION)") : "SEARCHING..."),
             20, 180, 20, isDone ? (solutionFound ? DARKGREEN : RED) : DARKBLUE);
    DrawText(TextFormat("Solve time: %02i:%02i:%02i.%03i", solveHours, solveMinutes, solveSeconds, solveMilliseconds),
             20, 205, 20, DARKGRAY);
    DrawText(TextFormat("Iterations tried: %llu", static_cast<unsigned long long>(iterationCounter.load(std::memory_order_relaxed))),
             20, 230, 20, DARKGRAY);
    DrawText("Pieces ein-/ausblenden (Klick auf Box):", pieceTogglePanelX, pieceTogglePanelY - 28, 20, DARKGRAY);
    int visibleCount = 0;
    for (bool isVisible : pieceVisible) {
      if (isVisible) ++visibleCount;
    }
    DrawText(TextFormat("Sichtbar: %i/%i", visibleCount, static_cast<int>(pieceVisible.size())),
             pieceTogglePanelX, pieceTogglePanelY - 4, 18, DARKGRAY);
    for (int i = 0; i < static_cast<int>(pieceVisible.size()); ++i) {
      const int typeIndex = pieceIndexToType[i];
      const Color markerColor = pieceColors[i % pieceColors.size()];
      const int rowY = pieceTogglePanelY + i * pieceToggleRowHeight;
      DrawRectangleLines(pieceTogglePanelX, rowY, pieceToggleBoxSize, pieceToggleBoxSize, DARKGRAY);
      if (pieceVisible[i]) {
        DrawRectangle(pieceTogglePanelX + 3, rowY + 3, pieceToggleBoxSize - 5, pieceToggleBoxSize - 5, markerColor);
      }
      DrawText(TextFormat("Piece %02i (%s)", i + 1, typeIndex == kPieceTypeA ? "A" : "B"),
               pieceTogglePanelX + pieceToggleBoxSize + 10, rowY - 1, 20, DARKGRAY);
    }
    DrawFPS(20, 255);

    EndDrawing();
  }

  stopRequested.store(true, std::memory_order_relaxed);
  if (solverThread.joinable()) {
    solverThread.join();
  }

  CloseWindow();
  return 0;
}
