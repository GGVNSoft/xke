#pragma once
#include "TYPES.H"

/* ACPI: firmware tables and the power management block behind them.
 * Xeno has no AML interpreter, so only the static tables are read:
 * RSDP -> RSDT/XSDT -> FADT -> DSDT (_S5_ for the sleep type). */

int  acpi_init(u64 rsdp);      /* 0 = tables parsed, PM1a_CNT known  */
void acpi_dump(void);          /* report of everything found         */
int  acpi_poweroff(void);      /* 0 = SLP_EN written, machine down   */

/* Battery (PNP0C0A): a slice of AML just big enough for _BIF/_BST -
 * names, integers, strings and a Package Return.  Anything else the
 * firmware method may do (If, Field access) is reported, not guessed. */
int  acpi_battery(void);                       /* scan DSDT + SSDTs    */
int  acpi_battery_scan(const u64 *tables, int n);
void acpi_battery_dump(void);                  /* print _BIF/_BST      */
