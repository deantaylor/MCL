/* Justin Mammarella jmamma@gmail.com 2018 */

#ifndef GRIDSAVEPAGE_H__
#define GRIDSAVEPAGE_H__

#include "GUI/Pages/Grid/GridIOPage.h"

class GridSavePage : public GridIOPage {

public:
  GridSavePage(Encoder *e1 = NULL,
               Encoder *e2 = NULL, Encoder *e3 = NULL, Encoder *e4 = NULL)
      : GridIOPage(e1, e2, e3, e4) {}
  void save();
#if defined(__wasm__)
  uint8_t monome_confirm_row = 255;
  uint16_t monome_confirm_mask = 0;
  bool monome_save_slot(uint8_t row, uint16_t mask, bool confirmed = false);
  void cleanup() override;
#endif
  bool handleEvent(gui_event_t *event) override;
  void group_select() override;
  void action() override { save(); }
  void display_at(uint8_t y_offset);
  void display() override;
  void init() override;
};

#endif /* GRIDSAVEPAGE_H__ */
