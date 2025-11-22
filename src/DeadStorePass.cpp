// src/DeadStorePass.cpp
#include "llvm/IR/Function.h"
#include "llvm/IR/PassManager.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Value.h"
#include "llvm/IR/Constants.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/Analysis/MemoryLocation.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Analysis/AliasAnalysis.h"

#if __has_include("llvm/Analysis/MemorySSA.h") && __has_include("llvm/Analysis/MemorySSAAnalysis.h")
#define HAVE_MEMORYSSA 1
#include "llvm/Analysis/MemorySSA.h"
#include "llvm/Analysis/MemorySSAAnalysis.h"
#else
#define HAVE_MEMORYSSA 0

namespace llvm
{
    class MemorySSA;
    class MemorySSAAnalysis;
    class MemoryAccess;
}
#endif

using namespace llvm;

namespace
{

    // Return true if all GEP indices are constant zeros (so the GEP is a no-op address projection).
    static bool isGEPAllZeroIndices(const GetElementPtrInst *GEP)
    {
        for (const Use &U : GEP->indices())
        {
            if (auto *CI = dyn_cast<ConstantInt>(U.get()))
            {
                if (!CI->isZero())
                    return false;
            }
            else
            {
                return false;
            }
        }
        return true;
    }

    // Canonicalize pointer-like values: strip pointer casts and collapse trivial GEPs (all-zero indices).
    // Example: bitcast (getelementptr %p, 0, 0)  -> canonicalizes to %p
    static Value *canonicalizePointer(Value *V)
    {
        if (!V)
            return nullptr;

        // loop to collapse nested trivial wrappers
        for (int iter = 0; iter < 8; ++iter)
        { // bounded loop to avoid infinite cycles
            // Strip bitcasts/addrspace casts, etc.
            Value *Stripped = V->stripPointerCasts();
            if (Stripped != V)
            {
                V = Stripped;
                continue;
            }

            // Collapse trivial GEPs
            if (GetElementPtrInst *GEP = dyn_cast<GetElementPtrInst>(V))
            {
                if (isGEPAllZeroIndices(GEP))
                {
                    V = GEP->getPointerOperand()->stripPointerCasts();
                    continue;
                }
            }

            // canonicalization for load-of-alloca is handled by caller
            break;
        }

        return V;
    }

    struct DeadStorePass : public PassInfoMixin<DeadStorePass>
    {
        PreservedAnalyses run(Function &F, FunctionAnalysisManager &FAM)
        {
            bool changed = false;

            AAResults &AA = FAM.getResult<AAManager>(F);

#if HAVE_MEMORYSSA
            MemorySSA *MSS = nullptr;
            if (auto *MSSAAnalysis = FAM.getCachedResult<MemorySSAAnalysis>(F))
                MSS = MSSAAnalysis->getMSSA();
#else
            MemorySSA *MSS = nullptr;
#endif

            // Iterate per-basic-block (so forward-scanning is easy)
            for (BasicBlock &BB : F)
            {
                SmallVector<Instruction *, 64> BBInstructions;
                for (Instruction &I : BB)
                    BBInstructions.push_back(&I);

                for (size_t i = 0; i < BBInstructions.size(); ++i)
                {
                    Instruction *I = BBInstructions[i];
                    auto *SI = dyn_cast<StoreInst>(I);
                    if (!SI)
                        continue;
                    if (SI->isVolatile())
                        continue;

                    Value *origPtrRaw = SI->getPointerOperand();
                    Value *origPtrCan = canonicalizePointer(origPtrRaw);
                    // only consider stores whose pointer target is local (alloca) or easily resolvable
                    // We'll be conservative: require orig canonical pointer to be an Alloca or similar.
                    // But still allow comparisons by canonical pointer equality below.
                    // (We do not require orig to be Alloca to allow equality checks.)

                    // Prepare pointer-container map: maps pointer-container alloca -> canonical pointer Value*
                    DenseMap<AllocaInst *, Value *> pointerContainerMap;

#if HAVE_MEMORYSSA
                    MemoryAccess *storeMA = (MSS ? MSS->getMemoryAccess(SI) : nullptr);
#endif

                    bool isDead = false;
                    bool stopScan = false;

                    // Forward scan inside the block
                    for (size_t j = i + 1; j < BBInstructions.size() && !stopScan; ++j)
                    {
                        Instruction *J = BBInstructions[j];

                        // 1) Track stores that write pointer values into local pointer-allocas
                        if (auto *StoreToContainer = dyn_cast<StoreInst>(J))
                        {
                            Value *destPtrRaw = StoreToContainer->getPointerOperand();
                            Value *storedValRaw = StoreToContainer->getValueOperand();

                            Value *destPtrStripped = destPtrRaw->stripPointerCasts();
                            if (AllocaInst *destAlloca = dyn_cast<AllocaInst>(destPtrStripped))
                            {
                                Type *allocElemTy = destAlloca->getAllocatedType();
                                if (allocElemTy->isPointerTy() && storedValRaw->getType()->isPointerTy())
                                {
                                    // Resolve storedVal canonical pointer:
                                    Value *canonicalStoredPtr = canonicalizePointer(storedValRaw);

                                    // If storedValRaw is a load from another alloca container, and we have a recorded canonical
                                    if (LoadInst *LI = dyn_cast<LoadInst>(storedValRaw))
                                    {
                                        Value *loadFrom = LI->getPointerOperand()->stripPointerCasts();
                                        if (AllocaInst *srcAlloc = dyn_cast<AllocaInst>(loadFrom))
                                        {
                                            auto it = pointerContainerMap.find(srcAlloc);
                                            if (it != pointerContainerMap.end())
                                            {
                                                canonicalStoredPtr = it->second;
                                            }
                                            else
                                            {
                                                // no recorded canonical pointer; fallback to canonicalized load value
                                                canonicalStoredPtr = canonicalizePointer(storedValRaw);
                                            }
                                        }
                                    }

                                    pointerContainerMap[destAlloca] = canonicalStoredPtr;
                                }
                            }
                        } // end store-to-container tracking

                        // 2) Check if J is a Store (potential overwrite)
                        if (auto *SJ = dyn_cast<StoreInst>(J))
                        {
                            if (SJ->isVolatile())
                            {
                                stopScan = true;
                                break;
                            }

                            // First: alias analysis check (conservative)
                            AliasResult ar = AA.alias(MemoryLocation::get(SI), MemoryLocation::get(SJ));
                            if (ar == AliasResult::MustAlias)
                            {
                                isDead = true;
                                break;
                            }

                            // Next: pointer-provenance checks (canonicalized)
                            // Case A: SJ's pointer operand is a load from a container alloca
                            if (LoadInst *loadPtr = dyn_cast<LoadInst>(SJ->getPointerOperand()))
                            {
                                Value *loadFrom = loadPtr->getPointerOperand()->stripPointerCasts();
                                if (AllocaInst *containerAlloca = dyn_cast<AllocaInst>(loadFrom))
                                {
                                    auto it = pointerContainerMap.find(containerAlloca);
                                    if (it != pointerContainerMap.end())
                                    {
                                        Value *canonicalPtrStoredInContainer = it->second;
                                        Value *origCan = origPtrCan;
                                        // canonicalize both sides (extra safety)
                                        canonicalPtrStoredInContainer = canonicalizePointer(canonicalPtrStoredInContainer);
                                        origCan = canonicalizePointer(origCan);
                                        if (canonicalPtrStoredInContainer == origCan && canonicalPtrStoredInContainer != nullptr)
                                        {
                                            isDead = true;
                                            break;
                                        }
                                    }
                                }
                            }

                            // Case B: SJ directly uses the exact same canonical pointer value
                            Value *sjPtrCan = canonicalizePointer(SJ->getPointerOperand());
                            if (sjPtrCan && origPtrCan && sjPtrCan == origPtrCan)
                            {
                                isDead = true;
                                break;
                            }

                            // If not proven, continue scanning.
                        }

                        // 3) Loads that may read our value -> stop scanning (conservative)
                        if (auto *LJ = dyn_cast<LoadInst>(J))
                        {
                            if (LJ->isVolatile())
                            {
                                stopScan = true;
                                break;
                            }
                            AliasResult ar = AA.alias(MemoryLocation::get(SI), MemoryLocation::get(LJ));
                            if (ar != AliasResult::NoAlias)
                            {
                                stopScan = true;
                                break;
                            }
                        }

                        // 4) Ignore debug intrinsics and lifetime markers
                        if (auto *II = dyn_cast<IntrinsicInst>(J))
                        {
                            if (isa<DbgInfoIntrinsic>(II))
                                continue;
                            if (II->getIntrinsicID() == Intrinsic::lifetime_start ||
                                II->getIntrinsicID() == Intrinsic::lifetime_end)
                                continue;
                        }

                        // 5) Calls / inline asm -> be conservative and stop
                        if (isa<CallBase>(J) || isa<InlineAsm>(J))
                        {
                            stopScan = true;
                            break;
                        }
                    } // end forward scan

                    if (isDead)
                    {
                        SI->eraseFromParent();
                        changed = true;
                        // Not updating BBInstructions is fine: we won't revisit earlier indices.
                    }
                } // per-instruction
            } // per-BB

            return (changed ? PreservedAnalyses::none() : PreservedAnalyses::all());
        }
    };

} // namespace

extern "C" ::llvm::PassPluginLibraryInfo llvmGetPassPluginInfo()
{
    return {LLVM_PLUGIN_API_VERSION, "DeadStorePass", LLVM_VERSION_STRING,
            [](PassBuilder &PB)
            {
                PB.registerPipelineParsingCallback(
                    [](StringRef Name, FunctionPassManager &FPM,
                       ArrayRef<PassBuilder::PipelineElement>)
                    {
                        if (Name == "dead-store-pass")
                        {
                            FPM.addPass(DeadStorePass());
                            return true;
                        }
                        return false;
                    });
            }};
}
