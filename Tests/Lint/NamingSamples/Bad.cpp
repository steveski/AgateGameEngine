// The misnamed counterparts of Good.cpp. Every line that ends with "// EXPECT: <kind>" declares one identifier that
// breaks the naming rule of that kind (docs/CodeStyle.md §1, docs/Design/Testing.md §9.2); <kind> is the kind text of
// clang-tidy's readability-identifier-naming diagnostic. "Lint: NamingSamples" requires exactly these (line, kind)
// pairs and no other diagnostic, and they cover every kind that .clang-tidy configures. The main tidy run skips this
// file; the rest of it is clean, so that a diagnostic of another check would show up here too.

#define SAMPLE_SQUARE(value) ((value) * (value)) // EXPECT: macro definition

namespace {

	namespace naming_samples { // EXPECT: namespace

		enum class shape_kind // EXPECT: enum
		{
			circle, // EXPECT: enum constant
			Square
		};

		struct shape_specification // EXPECT: struct
		{
			shape_kind kind = shape_kind::Square; // EXPECT: public member
			int SideLength = 2;
		};

		union number_bits // EXPECT: union
		{
			int Signed;
			unsigned int Unsigned;
		};

		using length = int;        // EXPECT: type alias
		typedef unsigned int mask; // EXPECT: typedef

		template<typename value_type>                                    // EXPECT: template parameter
		concept addable = requires(value_type value) { value + value; }; // EXPECT: concept

		template<addable T>
		T twice(T value) // EXPECT: function
		{
			return value + value;
		}

		class shape // EXPECT: class
		{
		public:
			static constexpr int max_corners = 4; // EXPECT: constexpr variable
			static const int defaultCorners = 4;  // EXPECT: class constant
			static inline int created = 0;        // EXPECT: class member

			explicit shape(shape_specification Specification) // EXPECT: parameter
				: specification(Specification)
			{
				++created;
			}

			length get_side_length() const { return specification.SideLength; } // EXPECT: method
			int GetRevision() const { return revision; }
			const int* begin() const { return m_Corners; }
			const int* end() const { return m_Corners + max_corners; }
		protected:
			int revision = 1; // EXPECT: protected member
		private:
			shape_specification specification; // EXPECT: private member
			int m_Corners[max_corners] = { 1, 2, 3, 4 };
		};

		const int shape_limit = 16;    // EXPECT: global constant
		constexpr int layer_count = 3; // EXPECT: constexpr variable
		int shapeCount = 0;            // EXPECT: global variable

		int CountShapes()
		{
			static int calls = 0;            // EXPECT: static variable
			static const int call_limit = 8; // EXPECT: static constant
			++calls;

			const shape_specification Specification = {};  // EXPECT: local variable
			const auto [Kind, sideLength] = Specification; // EXPECT: local variable
			const shape sample(Specification);
			int cornerSum = 0;
			for (const int corner : sample)
			{
				cornerSum += corner;
			}
			const auto square = [](int Edge) { return SAMPLE_SQUARE(Edge); }; // EXPECT: parameter

			number_bits bits = {};
			bits.Signed = layer_count;
			const int limit = Kind == shape_kind::circle ? shape_limit : call_limit;
			shapeCount += shape::created;
			return twice(square(sideLength)) + cornerSum + sample.get_side_length() + sample.GetRevision() + limit
				+ bits.Signed + shape::defaultCorners + calls + shapeCount;
		}

	}

	// Used once, so the file-local declarations above count as used.
	[[maybe_unused]] int RunNamingSamples()
	{
		return naming_samples::CountShapes();
	}

}
