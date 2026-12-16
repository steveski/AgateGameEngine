#include "oxpch.h"

#include "Onyx/Scene/Scene.h"

// WP 3.0's stub definitions (Arch D109): the engine and the test executables link before WP 3.3 replaces this file
// with the scene core. The validators report Unsupported, CreateEntity creates nothing and returns an invalid Entity,
// lookups find nothing and CheckInvariants fails with a message naming the stub.
namespace Onyx {

	namespace {

		// The result of every stubbed operation that returns a Result
		Error MakeStubError(std::string_view operation)
		{
			return Error{ .Code = ErrorCode::Unsupported,
				.Message = fmt::format("{} is unsupported: the Scene core is a stub", operation),
				.Hint = "WP 3.3 implements Scene's entities, hierarchy and transforms (Arch D109)" };
		}

	}

	// The UUID map, roots, request FIFO, deferral depth, observer and traversal guard of WP 3.3
	struct Scene::Implementation
	{};

	Scene::Scene(std::string name)
		: m_Name(std::move(name))
	{}

	Scene::~Scene() = default;

	Result<void> Scene::ValidateEntityName(std::string_view, std::string_view, ErrorCode)
	{
		return MakeStubError("Scene::ValidateEntityName");
	}

	Result<void> Scene::ValidateTag(std::string_view, std::string_view, ErrorCode)
	{
		return MakeStubError("Scene::ValidateTag");
	}

	Entity Scene::CreateEntity(const std::string&, UUID)
	{
		return {};
	}

	Entity Scene::FindEntityByUUID(UUID) const
	{
		return {};
	}

	Entity Scene::FindEntityByName(std::string_view) const
	{
		return {};
	}

	Entity Scene::Resolve(const EntityHandle&) const
	{
		return {};
	}

	uint32_t Scene::GetEntityIndex(Entity) const
	{
		return 0;
	}

	Entity Scene::FindEntityByIndex(uint32_t) const
	{
		return {};
	}

	std::vector<Entity> Scene::FindAllWithTag(std::string_view) const
	{
		return {};
	}

	Entity Scene::FindPrimaryCamera() const
	{
		return {};
	}

	size_t Scene::GetEntityCount() const
	{
		return 0;
	}

	bool Scene::CheckInvariants(std::string& failure) const
	{
		failure = "Scene::CheckInvariants is unsupported: the Scene core is a stub (WP 3.3)";
		return false;
	}

	Entity Scene::FindFirstActiveWith(entt::id_type) const
	{
		return {};
	}

	Entity Scene::CreateEntityUnannounced(const std::string&, UUID, bool)
	{
		return {};
	}

	void Scene::AnnounceCreatedSubtree(Entity)
	{}

}
