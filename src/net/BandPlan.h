#pragma once
#include <QtGlobal>

// How the bands are used in the United States. Where phone starts is the FCC's rule (47 CFR 97.305, with 60 m as
// it is since February 2026), for all license classes together. Where digital modes gather is custom: the ARRL band
// plan, stretched to take in the FT8 and FT4 frequencies.
enum class Segment { Cw, Digital, Phone, Beacons, All };
struct PlanSegment {
    qint64 low, high;
    Segment use;
};
inline constexpr PlanSegment kBandPlan[] = {
    {1800000, 1838000, Segment::Cw},       {1838000, 1843000, Segment::Digital},   {1843000, 2000000, Segment::Phone},
    {3500000, 3570000, Segment::Cw},       {3570000, 3600000, Segment::Digital},   {3600000, 4000000, Segment::Phone},
    // Four channels 2.8 kHz wide, and the segment for 9.15 W ERP.
    {5330600, 5333400, Segment::All},      {5346600, 5349400, Segment::All},       {5351500, 5366500, Segment::All},
    {5371600, 5374400, Segment::All},      {5403600, 5406400, Segment::All},
    {7000000, 7070000, Segment::Cw},       {7070000, 7125000, Segment::Digital},   {7125000, 7300000, Segment::Phone},
    {10100000, 10130000, Segment::Cw},     {10130000, 10150000, Segment::Digital},
    {14000000, 14070000, Segment::Cw},     {14070000, 14112000, Segment::Digital}, {14112000, 14150000, Segment::Cw},
    {14150000, 14350000, Segment::Phone},
    {18068000, 18100000, Segment::Cw},     {18100000, 18110000, Segment::Digital}, {18110000, 18168000, Segment::Phone},
    {21000000, 21070000, Segment::Cw},     {21070000, 21150000, Segment::Digital}, {21150000, 21200000, Segment::Cw},
    {21200000, 21450000, Segment::Phone},
    {24890000, 24915000, Segment::Cw},     {24915000, 24930000, Segment::Digital}, {24930000, 24990000, Segment::Phone},
    {28000000, 28070000, Segment::Cw},     {28070000, 28190000, Segment::Digital}, {28190000, 28300000, Segment::Beacons},
    {28300000, 29700000, Segment::Phone},
    {50000000, 50100000, Segment::Cw},     {50100000, 50300000, Segment::Phone},   {50300000, 50330000, Segment::Digital},
    {50330000, 54000000, Segment::All}};

// Kept for something else by custom, although nothing may be heard there: nobody should call CQ on them.
struct KeepClear { qint64 low, high; };
inline constexpr KeepClear kKeepClear[] = {
    // FT8, and FT4
    {1840000, 1843000},   {3573000, 3576000},   {7074000, 7077000},   {10136000, 10139000}, {14074000, 14077000}, {18100000, 18103000},
    {21074000, 21077000}, {24915000, 24918000}, {28074000, 28077000}, {50313000, 50326000},
    {3575000, 3578000},   {7047500, 7050500},   {10140000, 10143000}, {14080000, 14083000}, {18104000, 18107000}, {21140000, 21143000},
    {24919000, 24922000}, {28180000, 28183000}, {50318000, 50321000},
    // WSPR
    {1838000, 1838200},   {3570000, 3570200},   {7040000, 7040200},   {10140100, 10140300}, {14097000, 14097200}, {18106000, 18106200},
    {21096000, 21096200}, {24926000, 24926200}, {28126000, 28126200},
    // The NCDXF beacons
    {14099500, 14100500}, {18109500, 18110500}, {21149500, 21150500}, {24929500, 24930500}, {28199500, 28200500},
    // Pictures; emergency and maritime nets; calling and the DX window on 6 m
    {14230000, 14233000}, {14300000, 14303000}, {50100000, 50130000}};
