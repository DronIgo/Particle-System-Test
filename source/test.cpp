
#include <thread>
#include <mutex>
#include <atomic>
#include <array>
#include <random>
#define _USE_MATH_DEFINES
#include <math.h>

#include "./nvToolsExt.h"

#include "test.h"


// Just some hints on implementation
// You could remove all of them

const int MAX_NUM_EFFECTS = 2048;
const int PARTICLES_PER_EFFECT = 64;
const float GRAVITY = 9.8;
const float START_SPEED_MIN = 5.0;
const float START_SPEED_MAX = 15.0;

static std::atomic_int globalTime;
static std::atomic_bool workerMustExit = false;
static std::array<std::pair<float, float>, MAX_NUM_EFFECTS * PARTICLES_PER_EFFECT> particles;
static std::array<std::pair<float, float>, MAX_NUM_EFFECTS* PARTICLES_PER_EFFECT> velocities;
static std::array<std::atomic_bool, MAX_NUM_EFFECTS> updating;
static std::atomic_int circularIndex = 0;

// some code

void WorkerThread(void)
{
	while (!workerMustExit)
	{
		nvtxRangePush(__FUNCTION__);

		static int lastTime = 0;
		const int time = globalTime.load();
		const int delta = time - lastTime;
		lastTime = time;

		if (delta > 0)
		{
			for (int i = 0; i < MAX_NUM_EFFECTS; ++i) {
				if (!updating[i].load()) {
					for (int p = 0; p < PARTICLES_PER_EFFECT; ++p) {
						if (particles[i * PARTICLES_PER_EFFECT + p].first > 0) {
							particles[i * PARTICLES_PER_EFFECT + p].first +=
								velocities[i * PARTICLES_PER_EFFECT + p].first * ((float)delta / 1000.0f);
							particles[i * PARTICLES_PER_EFFECT + p].second +=
								velocities[i * PARTICLES_PER_EFFECT + p].second * ((float)delta / 1000.0f);
							velocities[i * PARTICLES_PER_EFFECT + p].second -= GRAVITY * ((float)delta / 1000.0f);
						}
					}
				}
			}
		}

		static const int MIN_UPDATE_PERIOD_MS = 10;
		if (delta < MIN_UPDATE_PERIOD_MS)
			std::this_thread::sleep_for(std::chrono::milliseconds(MIN_UPDATE_PERIOD_MS - delta));

		nvtxRangePop();
	}
}

void RenderThread() {
	while (!workerMustExit)
	{
		nvtxRangePush(__FUNCTION__);
		test::render();
		nvtxRangePop();
	}
}

std::pair<float, float> generatePointInRing(float innerRad, float outerRad) {
	static std::random_device rd;
	static std::mt19937 e2(rd());
	static std::uniform_real_distribution<float> dist(0.0, 1.0);

	float angle = dist(e2) * 2.0 * M_PI;
	float radius = innerRad + (outerRad - innerRad) * dist(e2);

	return { radius * cos(angle), radius * sin(angle) };
}

void test::init(void)
{
	// some code
	for (size_t p = 0; p < MAX_NUM_EFFECTS * PARTICLES_PER_EFFECT; ++p) {
		particles[p] = { -1.0, -1.0 };
		velocities[p] = { 0.0, 0.0 };
	}

	for (size_t e = 0; e < MAX_NUM_EFFECTS; ++e) {
		updating[e].store(false);
	}

	std::thread workerThread(WorkerThread);
	workerThread.detach(); // Glut + MSVC = join hangs in atexit()

	std::thread renderThread(RenderThread);
	renderThread.detach();
	// some code
}

void test::term(void)
{
	// some code

	workerMustExit = true;

	// some code
}

void test::render(void)
{
	// some code

	for (size_t e = 0; e < MAX_NUM_EFFECTS; ++e) {
		for (size_t p = 0; p < PARTICLES_PER_EFFECT; ++p) {
			std::pair<float, float> particle = particles[e * PARTICLES_PER_EFFECT + p];
			platform::drawPoint(particle.first, particle.second, 1.0, 1.0, 0.0, 1.0);
		}
	}

	// some code
}

void test::update(int dt)
{
	// some code

	globalTime.fetch_add(dt);

	// some code
}

void test::on_click(int x, int y)
{
	y = test::SCREEN_HEIGHT - y;
	int index = circularIndex.fetch_add(1);
	index = index % 64;
	updating[index].store(true);
	for (int p = 0; p < PARTICLES_PER_EFFECT; ++p) {
		particles[index * PARTICLES_PER_EFFECT + p] = { x, y };
		velocities[index * PARTICLES_PER_EFFECT + p] = generatePointInRing(START_SPEED_MIN, START_SPEED_MAX);
	}
	updating[index].store(false);
}