#pragma once 

namespace Dark::Math
{
	class Vector2f;
	class Vector3f;

	struct Vect4f
	{
		float x;
		float y;
		float z;
		float w;

		static const Vect4f ZERO;
		static const Vect4f ONE;
		static const Vect4f X_AXIS;
		static const Vect4f Y_AXIS;
		static const Vect4f Z_AXIS;
		static const Vect4f W_AXIS;

		static const Vect4f BLACK;
		static const Vect4f RED;
		static const Vect4f GREEN;
		static const Vect4f BLUE;
		static const Vect4f WHITE;
	};

	class Vector4f final : public Vect4f
	{
	public:
		// Defaulted so value-initialization (including "v = {}") zeros x, y, z, w.
		// A plain Vector4f v; stays uninitialized.
		Vector4f() = default;
		Vector4f(float x, float y, float z, float w);
		Vector4f(const Vector3f& vector, float w);
		Vector4f(const Vect4f& Vector);
		Vector4f(const Vector4f& Vector) noexcept = default;
		Vector4f(Vector4f&& Vector) noexcept = default;

		// Operators
		Vector4f& operator=(const Vector4f& Vector) noexcept = default;
		Vector4f& operator=(Vector4f&& Vector) noexcept = default;
		// No operator=(const Vect4f&): with it, "v = {}" is ambiguous under clang and GCC. A Vect4f
		// still assigns through the converting constructor.

		// member access
		float operator[] (int iPos) const;
		float& operator[] (int iPos);

		// comparison
		bool operator== (const Vector4f& Vector) const;
		bool operator!= (const Vector4f& Vector) const;

		// arithmetic operations
		Vector4f operator+ (const Vector4f& Vector) const;
		Vector4f operator- (const Vector4f& Vector) const;
		Vector4f operator* (const Vector4f& Vector) const;
		Vector4f operator/ (const Vector4f& Vector) const;

		Vector4f operator+ (float fScalar) const;
		Vector4f operator- (float fScalar) const;
		Vector4f operator* (float fScalar) const;
		Vector4f operator/ (float fScalar) const;

		Vector4f operator- () const;

		// arithmetic updates
		Vector4f& operator+= (const Vector4f& Vector);
		Vector4f& operator-= (const Vector4f& Vector);
		Vector4f& operator*= (const Vector4f& Vector);
		Vector4f& operator/= (const Vector4f& Vector);

		Vector4f& operator+= (float fScalar);
		Vector4f& operator-= (float fScalar);
		Vector4f& operator*= (float fScalar);
		Vector4f& operator/= (float fScalar);

		unsigned int toARGB();
		unsigned int toRGBA();
		void fromARGB(unsigned int color);

		Vector3f xyz() const;
		Vector2f xy() const;

		// vector operations
		void  Clamp();
		float Dot(const Vector4f& vector) const;	// Dot is the sameness of two vectors, 1 is the 100% same, 0 is 100% different.
		void  Normalize();							// Make length 1
		float Magnitude() const;
		bool  IsNaN() const;

	};
}

