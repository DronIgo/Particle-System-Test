#include <utility>

namespace test
{
	const float SCREEN_WIDTH = 1024;
	const float SCREEN_HEIGHT = 768;

	//return random float form 0.0 to 1.0
	float randFloat();
	//generates a random point in a circular ring within the range [innerRad, outerRad] from center
	std::pair<float, float> generatePointInRing(float innerRad, float outerRad);
	//adds new effect to effectQueue
	void addExplosion(float x, float y);

	void render(void); // Only platform::drawPoint should be used
	void update(int dt); // dt in milliseconds
	void on_click(int x, int y); // x, y - in pixels

	void init(void);
	void term(void);
};

namespace platform
{
	void drawPoint(float x, float y, float r, float g, float b, float a);
};