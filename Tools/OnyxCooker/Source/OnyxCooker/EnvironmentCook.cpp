#include "OnyxCooker/EnvironmentCook.h"

#include "Onyx/Asset/AssetDiagnostics.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Core/UUID.h"
#include "Onyx/Platform/FileSystem.h"
#include "OnyxCooker/CookerArguments.h"
#include "OnyxCooker/CookerExit.h"
#include "OnyxCooker/CookerOutput.h"
#include "OnyxTools/Cook/AssetCooker.h"
#include "OnyxTools/Import/AssetImporter.h"
#include "OnyxTools/Import/EnvironmentImporter.h"

#include <cstdint>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace Onyx::Cooker {

	namespace {

		// Keeps the one product of an environment import, (Environment, 0)
		class EnvironmentProductSink final : public IProductSink
		{
		public:
			Result<void> Write(AssetType type, uint32_t index, Buffer cookedBytes) override
			{
				OX_ASSERT(type == AssetType::Environment && index == 0 && !m_Product.has_value(),
					"EnvironmentImporter wrote product ({}, {}) besides (Environment, 0)", GetAssetTypeName(type),
					index);
				m_Product = std::move(cookedBytes);
				return {};
			}

			const std::optional<Buffer>& GetProduct() const { return m_Product; }
		private:
			std::optional<Buffer> m_Product;
		};

		CookerExit CookEnvironment(const std::string& input, const std::string& output)
		{
			// The project path that the file would have; it names the source in the importer's diagnostics
			const Result<ImportSource> source = ReadImportSource(input, fmt::format("Assets/{}", GetFileName(input)),
				AssetType::Environment, AssetHandle(), std::monostate());
			if (!source.IsOk())
			{
				OX_ERROR("{} cannot be cooked: {}", input, source.GetError().ToString());
				return CookerExit::Failure;
			}

			EnvironmentProductSink sink;
			const ImportResult imported = EnvironmentImporter().Import(source.GetValue(), {}, sink);
			for (const AssetDiagnostic& diagnostic : imported.Diagnostics)
				LogDiagnostic(diagnostic, input);
			const std::optional<Buffer>& product = sink.GetProduct();
			OX_ASSERT(!imported.Succeeded || product.has_value(),
				"EnvironmentImporter succeeded on {} without its product", input);
			if (!imported.Succeeded || !product.has_value())
				return CookerExit::Failure;

			const Result<void> written = FileSystem::WriteFileAtomic(output, product->GetBytes());
			if (!written.IsOk())
			{
				OX_ERROR("The engine environment {} cannot be written: {}", output, written.GetError().ToString());
				return CookerExit::Failure;
			}
			return CookerExit::Success;
		}

	}

	CookerExit RunEnvironmentCook(const CookerArguments& arguments)
	{
		OX_ASSERT(arguments.Mode == CookerMode::EngineEnvironment, "RunEnvironmentCook runs the engine form only");

		const Result<std::string> input = FileSystem::MakeAbsolute(arguments.Input);
		if (!input.IsOk())
		{
			OX_ERROR("{} cannot be cooked: {}", arguments.Input, input.GetError().ToString());
			return CookerExit::Failure;
		}
		const Result<std::string> output = FileSystem::MakeAbsolute(arguments.Output);
		if (!output.IsOk())
		{
			OX_ERROR("The engine environment {} cannot be written: {}", arguments.Output, output.GetError().ToString());
			return CookerExit::Failure;
		}

		// As in AssetCooker::Cook: the unwinding has freed what the import held, and nothing was written
		try
		{
			return CookEnvironment(input.GetValue(), output.GetValue());
		}
		catch (const std::bad_alloc&)
		{
			OX_ERROR("Cooking {} ran out of memory", input.GetValue());
			return CookerExit::Failure;
		}
	}

}
