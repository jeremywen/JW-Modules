#include "../src/NoteSeq16.cpp"
#include <cassert>
#include <cstdio>
#include <vector>

Plugin *pluginInstance = nullptr;

static bool pattern(int x, int y) {
	return (x * 7 + y * 11) % 19 == 0;
}

static void testLegacy(int columns) {
	NoteSeq16 module;
	json_t *data = json_object();
	json_t *cells = json_array();
	for (int y = 0; y < 16; y++)
		for (int x = 0; x < columns; x++)
			json_array_append_new(cells, json_integer(pattern(x, y)));
	json_object_set_new(data, "cells", cells);
	module.dataFromJson(data);
	json_decref(data);
	assert(module.rows == 16);
	assert(module.maxLength == 16);
	std::vector<bool> original(module.cells, module.cells + 16 * COLS);
	for (int y = 0; y < 16; y++)
		for (int x = 0; x < COLS; x++)
			assert(module.isCellOn(x, y) == (x < columns && pattern(x, y)));

	Module::ProcessArgs args{};
	args.sampleRate = 44100;
	args.sampleTime = 1.f / args.sampleRate;
	module.process(args);
	for (int input : {NoteSeq16::ROTATE_INPUT, NoteSeq16::FLIP_INPUT, NoteSeq16::SHIFT_INPUT}) {
		std::copy(original.begin(), original.end(), module.cells);
		module.gridChanged();
		module.inputs[input].setVoltage(10.f);
		module.process(args);
		for (int y = 0; y < 16; y++) {
			for (int x = 0; x < COLS; x++) {
				int sourceX = x;
				int sourceY = y;
				if (input == NoteSeq16::ROTATE_INPUT) {
					sourceX = (x / 16) * 16 + y;
					sourceY = 15 - x % 16;
				} else if (input == NoteSeq16::FLIP_INPUT) {
					sourceY = 15 - y;
				} else {
					sourceY = (y + 1) % 16;
				}
				assert(module.isCellOn(x, y) == original[sourceY * COLS + sourceX]);
			}
		}
		module.inputs[input].setVoltage(0.f);
		module.process(args);
	}
}

static void testHeightAndOutput() {
	NoteSeq16 module;
	module.setCellOn(0, 15, true);
	module.setCellOn(0, 2, true);
	module.params[NoteSeq16::SCALE_KNOB_PARAM].setValue(QuantizeUtils::NONE);
	float pitch = module.closestVoltageForRow(13);
	for (int rows : {32, 64, 128}) {
		module.setRows(rows);
		assert(module.isCellOn(0, rows - 1));
		assert(module.isCellOn(0, rows - 14));
		int *notes = module.getYValsFromBottomAtSeqPos(false);
		assert(notes[0] == 0 && notes[1] == 13 && notes[2] == -1);
		assert(module.closestVoltageForRow(notes[1]) == pitch);
		module.setCellOn(255, 0, true);
		json_t *data = module.dataToJson();
		assert(json_array_size(json_object_get(data, "cells")) == size_t(rows * COLS));
		NoteSeq16 restored;
		restored.dataFromJson(data);
		json_decref(data);
		assert(restored.rows == rows);
		for (int i = 0; i < rows * COLS; i++)
			assert(restored.cells[i] == module.cells[i]);
	}

	module.clearCells();
	module.setCellOn(0, 0, true);
	int *notes = module.getYValsFromBottomAtSeqPos(false);
	assert(notes[0] == 127 && notes[1] == -1);
	module.channels = 16;
	module.gateMode = NoteSeq16::CONTINUOUS;
	Module::ProcessArgs args{};
	args.sampleRate = 44100;
	args.sampleTime = 1.f / args.sampleRate;
	module.process(args);
	assert(module.outputs[NoteSeq16::POLY_GATE_OUTPUT].getVoltage(0) == 10.f);
	assert(module.outputs[NoteSeq16::POLY_VOCT_OUTPUT].getVoltage(0) == module.closestVoltageForRow(127));
	assert(module.outputs[NoteSeq16::POLY_GATE_OUTPUT].getVoltage(1) == 0.f);
	for (int y = 0; y < 128; y++)
		module.setCellOn(0, y, true);
	notes = module.getYValsFromBottomAtSeqPos(false);
	for (int i = 0; i < 16; i++)
		assert(notes[i] == i);
	module.clearCells();
	notes = module.getYValsFromBottomAtSeqPos(true);
	for (int i = 0; i < 16; i++)
		assert(notes[i] == i);

	module.setCellOn(0, 127, true);
	module.setCellOn(0, 0, true);
	module.setRows(16);
	assert(module.isCellOn(0, 15));
	module.setRows(128);
	assert(module.isCellOn(0, 127) && !module.isCellOn(0, 0));
}

static void testExtendedTransforms() {
	for (int rows : {32, 64, 128}) {
		NoteSeq16 module;
		module.setRows(rows);
		for (int y = 0; y < rows; y++)
			for (int x = 0; x < COLS; x++)
				module.setCellOn(x, y, pattern(x, y));
		module.rotateSquaresAcross(NoteSeq16::DIR_RIGHT);
		for (int y = 0; y < rows; y++)
			for (int x = 0; x < COLS; x++)
				assert(module.isCellOn(x, y) == pattern((x / 16) * 16 + y % 16, (y / 16) * 16 + 15 - x % 16));
		module.rotateSquaresAcross(NoteSeq16::DIR_LEFT);
		module.flipCells(NoteSeq16::DIR_VERT);
		for (int y = 0; y < rows; y++)
			for (int x = 0; x < COLS; x++)
				assert(module.isCellOn(x, y) == pattern(x, rows - 1 - y));
		module.flipCells(NoteSeq16::DIR_VERT);
		module.shiftCells(NoteSeq16::DIR_UP);
		for (int y = 0; y < rows; y++)
			for (int x = 0; x < COLS; x++)
				assert(module.isCellOn(x, y) == pattern(x, (y + 1) % rows));
		module.shiftCells(NoteSeq16::DIR_DOWN);
		for (int y = 0; y < rows; y++)
			for (int x = 0; x < COLS; x++)
				assert(module.isCellOn(x, y) == pattern(x, y));
	}
}

static void testScrolling(int rows) {
	NoteSeq16 module;
	NoteSeq16Display display;
	display.module = &module;
	display.box.size = Vec(188, 196);
	module.setRows(rows);
	display.step();
	assert(display.scrollY == (rows - 16) * HW);
	display.scrollY = 0;
	event::HoverScroll wheel{};
	wheel.scrollDelta = Vec(2, -3);
	display.onHoverScroll(wheel);
	assert(display.scrollX == 20 && display.scrollY == 30);

	event::Button click{};
	click.action = GLFW_PRESS;
	click.button = GLFW_MOUSE_BUTTON_LEFT;
	display.scrollX = 16 * HW;
	display.scrollY = (rows - 32) * HW;
	click.pos = Vec(HW * 0.5, HW * 0.5);
	display.onButton(click);
	assert(module.isCellOn(16, rows - 32));
	event::DragMove move{};
	move.mouseDelta = Vec(HW, HW);
	display.onDragMove(move);
	assert(module.isCellOn(17, rows - 31));
	display.onDragEnd(event::DragEnd{});

	click.pos = Vec(185, 0);
	display.onButton(click);
	assert(display.verticalScrollDragging && !display.cellDragging);
	assert(display.scrollY == 0);
	move.mouseDelta = Vec(0, 1000);
	display.onDragMove(move);
	assert(display.scrollY == display.maxScroll().y);
	display.onDragEnd(event::DragEnd{});
	display.scrollX = display.maxScroll().x;
	click.pos = Vec(0, 193);
	display.onButton(click);
	assert(display.scrollDragging && display.scrollX == 0);
	move.mouseDelta = Vec(1000, 0);
	display.onDragMove(move);
	assert(display.scrollX == display.maxScroll().x);
	display.onDragEnd(event::DragEnd{});
	module.setRows(16);
	display.step();
	assert(display.scrollY == 0);
	display.scrollX = 0;
	wheel.scrollDelta = Vec(0, -1);
	display.onHoverScroll(wheel);
	assert(display.scrollX == 10 && display.scrollY == 0);
	assert(!module.isCellOn(-1, 0) && !module.isCellOn(256, 0));
}

int main() {
	Context context;
	context.engine = new engine::Engine;
	contextSet(&context);
	testLegacy(16);
	testLegacy(256);
	testHeightAndOutput();
	testExtendedTransforms();
	testScrolling(64);
	testScrolling(128);
	std::puts("NoteSeq16 regression tests passed");
}
