// One correctly named declaration of every naming kind that .clang-tidy configures (docs/CodeStyle.md §1,
// docs/Design/Testing.md §9.2), plus the names its ignored regular expressions admit. "Lint: NamingSamples" requires
// that clang-tidy reports nothing here; Bad.cpp holds the misnamed counterparts. Everything is file-local, as
// misc-use-internal-linkage demands of a source file's helpers, and used, so the Onyx warning set stays silent.

// Macro: OX_ and UPPER_CASE; EnTT's two configuration macros are the exception (Scene.md EnTT.h).
#define OX_SAMPLE_SQUARE(value) ((value) * (value))
#define ENTT_USE_ATOMIC
#define ENTT_ASSERT(condition, message)

namespace {

	// Namespace: PascalCase.
	namespace NamingSamples {

		// Enum and enumerators: PascalCase.
		enum class ShapeKind
		{
			Circle,
			Square
		};

		// Struct and public fields: PascalCase.
		struct ShapeSpecification
		{
			ShapeKind Kind = ShapeKind::Square;
			int SideLength = 2;
		};

		// Union and its fields: PascalCase.
		union NumberBits
		{
			int Signed;
			unsigned int Unsigned;
		};

		// Type alias and typedef: PascalCase.
		using Length = int;
		typedef unsigned int Mask;

		// Concept and template parameter: PascalCase.
		template<typename T>
		concept Addable = requires(T value) { value + value; };

		// Function: PascalCase; parameter: camelCase.
		template<Addable T>
		T Twice(T value)
		{
			return value + value;
		}

		// Class: PascalCase; methods PascalCase, begin and end for range-for; constants PascalCase; static members
		// s_PascalCase; private and protected members m_PascalCase.
		class Shape
		{
		public:
			static constexpr int MaxCorners = 4;
			static const int DefaultCorners = 4;
			static inline int s_Created = 0;

			explicit Shape(ShapeSpecification specification)
				: m_Specification(specification)
			{
				++s_Created;
			}

			Length GetSideLength() const { return m_Specification.SideLength; }
			int GetRevision() const { return m_Revision; }
			const int* begin() const { return m_Corners; }
			const int* end() const { return m_Corners + MaxCorners; }
		protected:
			int m_Revision = 1;
		private:
			ShapeSpecification m_Specification;
			int m_Corners[MaxCorners] = { 1, 2, 3, 4 };
		};

		// Namespace-scope constants: PascalCase; variables g_PascalCase, and s_PascalCase for a file-local one
		// (clang-tidy classifies it as global, Testing.md §20 R13).
		const int ShapeLimit = 16;
		constexpr int LayerCount = 3;
		int g_ShapeCount = 0;
		int s_FileLocalCount = 0;

		int CountShapes()
		{
			// Function-local static: s_PascalCase; static constant: PascalCase.
			static int s_Calls = 0;
			static const int CallLimit = 8;
			++s_Calls;

			// Locals, also const ones and structured bindings, and lambda parameters: camelCase.
			const ShapeSpecification specification = {};
			const auto [kind, sideLength] = specification;
			const Shape shape(specification);
			int cornerSum = 0;
			for (const int corner : shape)
			{
				cornerSum += corner;
			}
			const auto square = [](int edge) { return OX_SAMPLE_SQUARE(edge); };

			NumberBits bits = {};
			bits.Signed = LayerCount;
			const int limit = kind == ShapeKind::Circle ? ShapeLimit : CallLimit;
			g_ShapeCount += Shape::s_Created + s_FileLocalCount;
			return Twice(square(sideLength)) + cornerSum + shape.GetSideLength() + shape.GetRevision() + limit
				+ bits.Signed + Shape::DefaultCorners + s_Calls + g_ShapeCount;
		}

	}

	// Used once, so the file-local declarations above count as used.
	[[maybe_unused]] int RunNamingSamples()
	{
		return NamingSamples::CountShapes();
	}

}
