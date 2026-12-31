#include "VansAnimationTypes.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <new>

using namespace VansGraphics;

namespace
{
    std::uint64_t ComputeCanonicalSkeletonSignature(const Skeleton& skeleton)
    {
        const auto& sourceSkeletonGuid = skeleton.sourceSkeletonGuid;
        const auto& bones = skeleton.bones;
        const auto& virtualBoneLinks = skeleton.virtualBoneLinks;
        using VirtualBoneLink = Skeleton::VirtualBoneLink;

			std::uint64_t hash = 14695981039346656037ull;
			const auto addByte = [&hash](unsigned char byte)
			{
				hash ^= byte;
				hash *= 1099511628211ull;
			};
			const auto addString = [&addByte](const std::string& value)
			{
				for (const unsigned char character : value)
					addByte(character);
				addByte(0xffu);
			};
			const auto addUint32 = [&addByte](std::uint32_t value)
			{
				for (int shift = 0; shift < 32; shift += 8)
					addByte(static_cast<unsigned char>((value >> shift) & 0xffu));
			};

			addString(sourceSkeletonGuid);
			addUint32(static_cast<std::uint32_t>(bones.size()));
			for (std::size_t index = 0; index < bones.size(); ++index)
			{
				const BoneInfo& bone = bones[index];
				addString(bone.guid);
				addString(bone.canonicalPath);
				addUint32(static_cast<std::uint32_t>(bone.parentIndex + 1));
				for (int column = 0; column < 4; ++column)
				{
					for (int row = 0; row < 4; ++row)
					{
						std::uint32_t bits = 0;
						std::memcpy(&bits, &bone.localTransform[column][row], sizeof(bits));
						addUint32(bits);
					}
				}
			}
			for (const VirtualBoneLink& link : virtualBoneLinks)
			{
				addUint32(static_cast<std::uint32_t>(link.boneIndex + 1));
				addUint32(static_cast<std::uint32_t>(link.sourceBoneIndex + 1));
				addUint32(static_cast<std::uint32_t>(link.targetBoneIndex + 1));
			}
			return hash;

    }

    struct SkeletonSignatureBoneInput
    {
        std::string guid, path;
        int parent = -1;
        glm::mat4 local{1.0f};
    };
    struct SkeletonSignatureMemo
    {
        std::uint64_t age = 0, value = 0;
        bool valid = false;
        std::string sourceGuid;
        std::vector<SkeletonSignatureBoneInput> bones;
        std::vector<std::array<int,3>> links;

        bool Matches(const Skeleton& skeleton) const
        {
            if (!valid || sourceGuid != skeleton.sourceSkeletonGuid ||
                bones.size() != skeleton.bones.size() || links.size() != skeleton.virtualBoneLinks.size())
                return false;
            static_assert(sizeof(glm::mat4) == 16 * sizeof(float));
            for (std::size_t i = 0; i < bones.size(); ++i)
            {
                const auto& a = bones[i];
                const auto& b = skeleton.bones[i];
                if (a.guid != b.guid || a.path != b.canonicalPath || a.parent != b.parentIndex ||
                    std::memcmp(&a.local, &b.localTransform, sizeof(glm::mat4)) != 0)
                    return false;
            }
            for (std::size_t i = 0; i < links.size(); ++i)
            {
                const auto& link = skeleton.virtualBoneLinks[i];
                if (links[i] != std::array<int,3>{link.boneIndex, link.sourceBoneIndex, link.targetBoneIndex})
                    return false;
            }
            return true;
        }
        void Capture(const Skeleton& skeleton, std::uint64_t signature, std::uint64_t serial)
        {
            valid = false;
            sourceGuid = skeleton.sourceSkeletonGuid;
            bones.resize(skeleton.bones.size());
            for (std::size_t i = 0; i < bones.size(); ++i)
            {
                const auto& bone = skeleton.bones[i];
                bones[i].guid = bone.guid;
                bones[i].path = bone.canonicalPath;
                bones[i].parent = bone.parentIndex;
                bones[i].local = bone.localTransform;
            }
            links.resize(skeleton.virtualBoneLinks.size());
            for (std::size_t i = 0; i < links.size(); ++i)
            {
                const auto& link = skeleton.virtualBoneLinks[i];
                links[i] = {link.boneIndex, link.sourceBoneIndex, link.targetBoneIndex};
            }
            value = signature;
            age = serial;
            valid = true;
        }
    };
    struct SkeletonSignatureThreadMemo
    {
        std::array<SkeletonSignatureMemo,16> entries;
        std::uint64_t serial = 0;
    };

    bool FitsSkeletonSignatureMemo(const Skeleton& skeleton)
    {
        constexpr std::size_t maximumBytes = 1024u * 1024u;
        if (skeleton.bones.size() > maximumBytes / sizeof(SkeletonSignatureBoneInput) ||
            skeleton.virtualBoneLinks.size() > maximumBytes / sizeof(std::array<int,3>))
            return false;
        std::size_t used = sizeof(SkeletonSignatureMemo) +
            skeleton.bones.size() * sizeof(SkeletonSignatureBoneInput) +
            skeleton.virtualBoneLinks.size() * sizeof(std::array<int,3>);
        const auto add = [&used, maximumBytes](std::size_t size)
        {
            if (used > maximumBytes || size > maximumBytes - used) return false;
            used += size;
            return true;
        };
        if (!add(skeleton.sourceSkeletonGuid.size())) return false;
        for (const auto& bone : skeleton.bones)
            if (!add(bone.guid.size()) || !add(bone.canonicalPath.size())) return false;
        return used <= maximumBytes;
    }
}

std::uint64_t Skeleton::ComputeSignature() const
{
    // 唯一兼容签名仍由原 FNV 算法生成；缓存只保存完整输入值，不借用骨架内存。
    // 完整输入值相同的骨架副本可以共享结果；原地编辑与地址复用仍需逐项验证。
    if (bones.empty())
        return ComputeCanonicalSkeletonSignature(*this);
    thread_local SkeletonSignatureThreadMemo memo;
    if (++memo.serial == 0)
    {
        for (auto& entry : memo.entries) entry.age = 0;
        memo.serial = 1;
    }
    SkeletonSignatureMemo* selected = nullptr;
    for (auto& entry : memo.entries)
    {
        if (entry.Matches(*this))
        {
            entry.age = memo.serial;
            return entry.value;
        }
        if (!selected && !entry.valid) selected = &entry;
    }
    const auto result = ComputeCanonicalSkeletonSignature(*this);
    if (!FitsSkeletonSignatureMemo(*this)) return result;
    if (!selected)
    {
        for (auto& entry : memo.entries)
            if (!entry.valid) { selected = &entry; break; }
        if (!selected)
            selected = &*std::min_element(memo.entries.begin(), memo.entries.end(),
                [](const auto& a, const auto& b) { return a.age < b.age; });
    }
    try { selected->Capture(*this, result, memo.serial); }
    catch (const std::bad_alloc&) { selected->valid = false; }
    return result;
}

VertexBoneData VansSkinInfluenceRow::Expand(const VansSkinInfluenceRow* extra) const
{
	VertexBoneData vertex{};
	for (unsigned i = 0; i < 4; ++i)
	{
		vertex.boneIDs[i] = i ? ids.boneIDs[i] : ids.boneIDs[0] & 255;
		vertex.weights[i] = values.weights[i];
		vertex.boneIDs[i + 4] = extra ? extra->ids.boneIDs[i] : 0;
		vertex.weights[i + 4] = extra ? extra->values.weights[i] : 0.f;
	}
	return vertex;
}

bool VansSkinInfluenceRow::Pack(const std::vector<VertexBoneData>& vertices,
	std::vector<VansSkinInfluenceRow>& rows)
{
	const auto hasExtra = [](const VertexBoneData& v) {
		return v.weights[4] != 0 || v.weights[5] != 0 || v.weights[6] != 0 || v.weights[7] != 0;
	};
	const size_t extras = std::count_if(vertices.begin(), vertices.end(), hasExtra);
	if (extras && vertices.size() > 0xffffffu) return false;
	rows.resize(vertices.size() + extras);
	size_t tail = vertices.size();
	for (size_t index = 0; index < vertices.size(); ++index)
	{
		const auto& vertex = vertices[index];
		const bool wide = hasExtra(vertex);
		for (unsigned i = 0; i < (wide ? 8u : 4u); ++i)
		{
			const float weight = vertex.weights[i];
			const auto joint = vertex.boneIDs[i];
			if (!std::isfinite(weight) || weight < 0 || (weight && uint32_t(joint) >= MAX_BONES)) return false;
			auto& row = rows[i < 4 ? index : tail];
			row.ids.boneIDs[i % 4] = uint32_t(joint) < MAX_BONES ? joint : 0;
			row.values.weights[i % 4] = weight;
		}
		if (wide)
		{
			rows[index].ids.boneIDs[0] |= static_cast<int>(uint32_t(tail - index) << 8);
			++tail;
		}
	}
	return true;
}

bool VansSkinInfluenceRow::Unpack(const std::vector<VansSkinInfluenceRow>& rows, size_t count,
	std::vector<VertexBoneData>& vertices)
{
	if (count > rows.size() || rows.size() - count > count) return false;
	size_t tail = count;
	vertices.resize(count);
	for (size_t i = 0; i < count; ++i)
	{
		const auto offset = rows[i].ExtraOffset();
		if (offset && (tail >= rows.size() || offset != tail - i)) return false;
		vertices[i] = rows[i].Expand(offset ? &rows[tail++] : nullptr);
	}
	return tail == rows.size();
}

void VansGraphics::VertexBoneData::AddBoneInfluence(int boneID, float weight)
{
	// Find an empty slot first
	for (uint32_t i = 0; i < MAX_BONE_INFLUENCE; i++)
	{
		if (boneIDs[i] < 0)
		{
			boneIDs[i] = boneID;
			weights[i] = weight;
			return;
		}
	}

	// All slots full — replace the smallest weight if new weight is larger
	int   minIndex  = 0;
	float minWeight = weights[0];
	for (uint32_t i = 1; i < MAX_BONE_INFLUENCE; i++)
	{
		if (weights[i] < minWeight)
		{
			minWeight = weights[i];
			minIndex  = i;
		}
	}

	if (weight > minWeight)
	{
		boneIDs[minIndex] = boneID;
		weights[minIndex] = weight;
	}
}

void VansGraphics::VertexBoneData::Normalize()
{
	float maxWeight = 0.0f;
	for (uint32_t i = 0; i < MAX_BONE_INFLUENCE; i++)
	{
		if (boneIDs[i] >= 0 && std::isfinite(weights[i]) && weights[i] > 0.0f)
			maxWeight = std::max(maxWeight, weights[i]);
	}

	// Imported formats can contain very small, but still meaningful, positive
	// weights. Treating those vertices as unskinned leaves them in bind pose
	// while their neighbours animate, producing long stretched triangles.
	if (maxWeight > 0.0f)
	{
		float scaledSum = 0.0f;
		for (uint32_t i = 0; i < MAX_BONE_INFLUENCE; i++)
		{
			if (boneIDs[i] >= 0 && std::isfinite(weights[i]) && weights[i] > 0.0f)
				scaledSum += weights[i] / maxWeight;
		}
		if (!(scaledSum > 0.0f) || !std::isfinite(scaledSum))
			return;
		for (uint32_t i = 0; i < MAX_BONE_INFLUENCE; i++)
		{
			if (boneIDs[i] >= 0 && std::isfinite(weights[i]) && weights[i] > 0.0f)
				weights[i] = (weights[i] / maxWeight) / scaledSum;
		}
	}
}
